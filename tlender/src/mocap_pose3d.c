#include "mocap_pose3d.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mocap_models.h"
#include "platform.h"

#define PS 256      // the network's input (square)
#define PH 64       // its heatmap
#define PL 39       // landmarks out: the 33 points, the 2 alignment points, 4 more
#define PMAX 8      // regions per run

struct MocapPose3DNet {
    NnSession* s;
    bool dynamic;   // the CPU: any batch in one session
    NnSession* sb;  // the GPU: a session of batch PMAX opened on the first need
    char path[1100];
    NnDevice dev;
    float* buf;
    size_t buf_n;
    double t[2];
    int out_lm, out_flag, out_hm, out_world; // the outputs' indices (found by their sizes)
};

void mocap_pose3d_close(MocapPose3DNet* n) {
    if (!n) return;
    nn_close(n->s), nn_close(n->sb);
    free(n->buf);
    free(n);
}

const char* mocap_pose3d_device(const MocapPose3DNet* n) { return n && n->s ? nn_device_name(n->s) : ""; }
void mocap_pose3d_times(const MocapPose3DNet* n, double t[2]) {
    t[0] = n ? n->t[0] : 0, t[1] = n ? n->t[1] : 0;
}

MocapPose3DNet* mocap_pose3d_open(int set, NnDevice dev, char* err, size_t cap) {
    char tmp[256];
    if (!err) err = tmp, cap = sizeof tmp;
    bool high = set == MOCAP_SET_HIGH;
#ifdef __ANDROID__
    high = false;
    if (dev == NN_DEVICE_AUTO) dev = mocap_nn_best_device(false, NULL, 0);
#endif
    const MocapModelInfo* mi = mocap_model_find(high ? "pose3d-heavy" : "pose3d-full");
    if (!mi || !mocap_model_installed(mi)) {
        snprintf(err, cap, TR("O modelo %s não está instalado (baixe em Preferências > IA > Modelos do mocap por vídeo)."),
                 mi ? mi->name : "pose3d");
        return NULL;
    }
    MocapPose3DNet* n = calloc(1, sizeof *n);
    if (!n) return NULL;
    mocap_model_path(mi, NULL, n->path, sizeof n->path);
    n->s = nn_open_fixed(n->path, dev, 0, "N", 1, err, cap); // DirectML: fixed shapes are much faster
    if (n->s && nn_device(n->s) != NN_DEVICE_GPU) {
        nn_close(n->s);
        n->s = nn_open_file(n->path, dev == NN_DEVICE_GPU ? NN_DEVICE_CPU : dev, 0, err, cap);
        n->dynamic = true;
    }
    if (!n->s) {
        mocap_pose3d_close(n);
        return NULL;
    }
    n->dev = nn_device(n->s);
    // the outputs by their sizes: 195 landmarks, 1 flag, 256x256 segmentation, 64x64x39 heatmap, 117 world
    int no = nn_output_count(n->s);
    // the converted model keeps TFLite's order: Identity (landmarks), _1 (flag), _2 (segmentation), _3 (heatmap), _4
    // (world); checked on the first run by the sizes
    if (no >= 5) n->out_lm = 0, n->out_flag = 1, n->out_hm = 3, n->out_world = 4;
    else {
        snprintf(err, cap, "pose3d: %d saídas", no);
        mocap_pose3d_close(n);
        return NULL;
    }
    return n;
}

// --- Crop -------------------------------------------------------------------------------------------------------------

static inline void sample0(const MocapImage* im, float x, float y, float out[3]) { // bilinear, zero outside
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    float acc[3] = { 0, 0, 0 };
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            float w = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
            int xx = x0 + i, yy = y0 + j;
            if (w == 0.0f || xx < 0 || yy < 0 || xx >= im->w || yy >= im->h) continue;
            const uint8_t* p = im->px + (size_t)yy * im->stride + (size_t)xx * im->channels;
            acc[0] += w * p[0], acc[1] += w * p[1], acc[2] += w * p[2];
        }
    out[0] = acc[0], out[1] = acc[1], out[2] = acc[2];
}

typedef struct PCrop {
    const MocapImage* imgs;
    const int* img_of;
    const MocapPose3DRoi* roi;
    float* out;
    int first;
} PCrop;

// MediaPipe's ImageToTensor: the rotated rect onto the 256 tensor (RGB 0..1, zero border)
static void pcrop_row(void* arg, int r) {
    PCrop* c = arg;
    int i = r / PS, v = r % PS, gi = c->first + i;
    const MocapImage* im = &c->imgs[c->img_of ? c->img_of[gi] : 0];
    const MocapPose3DRoi* q = &c->roi[gi];
    float cs = cosf(q->rot), sn = sinf(q->rot);
    float* o = c->out + ((size_t)i * PS + v) * PS * 3;
    for (int u = 0; u < PS; u++) {
        float lx = ((float)u / (float)PS - 0.5f) * q->w, ly = ((float)v / (float)PS - 0.5f) * q->h;
        float px[3];
        sample0(im, q->cx + cs * lx - sn * ly, q->cy + sn * lx + cs * ly, px);
        for (int ch = 0; ch < 3; ch++) {
            float p = floorf(px[ch] + 0.5f);
            o[u * 3 + ch] = (p < 0 ? 0 : (p > 255 ? 255 : p)) / 255.0f;
        }
    }
}

static inline float sigm(float x) { return 1.0f / (1.0f + expf(-x)); }

bool mocap_pose3d_run(MocapPose3DNet* net, const MocapImage* imgs, const int* img_of, const MocapPose3DRoi* rois, int n,
                      MocapPose3D* out, char* err, size_t cap) {
    if (!net || !net->s) {
        if (err) snprintf(err, cap, "%s", TR("A rede do corpo em 3D não foi carregada."));
        return false;
    }
    bool ok = true;
    for (int first = 0, b = 0; first < n && ok; first += b) {
        int size = n - first < PMAX ? n - first : PMAX;
        if (!net->dynamic && size > 1 && size * 2 < PMAX) size = 1; // the GPU: batch 1, or PMAX padded
        if (!net->dynamic && size > 1) size = PMAX;
        b = n - first < size ? n - first : size;
        NnSession* s = net->s;
        if (!net->dynamic && size > 1) {
            if (!net->sb) net->sb = nn_open_fixed(net->path, net->dev, 0, "N", PMAX, err, cap);
            s = net->sb;
            if (!s) return false;
        }
        size_t need = (size_t)size * PS * PS * 3;
        if (net->buf_n < need) {
            float* nb = realloc(net->buf, need * sizeof(float));
            if (!nb) return false;
            net->buf = nb, net->buf_n = need;
        }
        double t0 = tl_time_seconds();
        PCrop c = { imgs, img_of, rois, net->buf, first };
        tl_parallel_for(b * PS, pcrop_row, &c);
        if (size > b) memset(net->buf + (size_t)b * PS * PS * 3, 0, sizeof(float) * (size_t)(size - b) * PS * PS * 3);
        double t1 = tl_time_seconds();
        NnTensor in = { nn_input_name(s, 0), net->buf, { size, PS, PS, 3 }, 4, NN_F32 };
        NnOutput o[5];
        memset(o, 0, sizeof o);
        for (int k = 0; k < 5; k++) o[k].name = nn_output_name(s, k);
        o[net->out_lm].alloc = o[net->out_flag].alloc = o[net->out_hm].alloc = o[net->out_world].alloc = true;
        ok = nn_run(s, &in, 1, o, 5, err, cap);
        if (ok && (o[net->out_lm].count != (size_t)size * PL * 5 || o[net->out_flag].count != (size_t)size ||
                   o[net->out_hm].count != (size_t)size * PH * PH * PL || o[net->out_world].count != (size_t)size * PL * 3)) {
            if (err) snprintf(err, cap, "pose3d: tamanhos das saídas");
            ok = false;
        }
        for (int i = 0; ok && i < b; i++) {
            MocapPose3D* p = &out[first + i];
            const MocapPose3DRoi* q = &rois[first + i];
            const float* lm = (const float*)o[net->out_lm].data + (size_t)i * PL * 5;
            const float* hm = (const float*)o[net->out_hm].data + (size_t)i * PH * PH * PL;
            const float* wd = (const float*)o[net->out_world].data + (size_t)i * PL * 3;
            p->roi = *q;
            p->presence = ((const float*)o[net->out_flag].data)[i];
            float cs = cosf(q->rot), sn = sinf(q->rot);
            float lx[PL], ly[PL];
            for (int k = 0; k < PL; k++) lx[k] = lm[k * 5] / PS, ly[k] = lm[k * 5 + 1] / PS;
            // MediaPipe's RefineLandmarksFromHeatmap (kernel 7, refined when the peak's confidence >= 0.5)
            for (int k = 0; k < PL; k++) {
                int ccol = (int)(lx[k] * PH), crow = (int)(ly[k] * PH);
                if (ccol < 0 || ccol >= PH || crow < 0 || crow >= PH) continue;
                float sum = 0, wc = 0, wr = 0, mx = 0;
                for (int r = crow - 3 < 0 ? 0 : crow - 3; r <= (crow + 3 > PH - 1 ? PH - 1 : crow + 3); r++)
                    for (int cc = ccol - 3 < 0 ? 0 : ccol - 3; cc <= (ccol + 3 > PH - 1 ? PH - 1 : ccol + 3); cc++) {
                        float cf = sigm(hm[((size_t)r * PH + cc) * PL + k]);
                        sum += cf, wc += (float)cc * cf, wr += (float)r * cf, mx = fmaxf(mx, cf);
                    }
                if (mx >= 0.5f && sum > 0) lx[k] = wc / PH / sum, ly[k] = wr / PH / sum;
            }
            float W = (float)imgs[img_of ? img_of[first + i] : 0].w, H = (float)imgs[img_of ? img_of[first + i] : 0].h;
            float rw = q->w / W, rh = q->h / H;
            for (int k = 0; k < PL; k++) {
                float x = lx[k] - 0.5f, y = ly[k] - 0.5f;
                float nx = (cs * x - sn * y) * rw + q->cx / W, ny = (sn * x + cs * y) * rh + q->cy / H;
                float px = nx * W, py = ny * H;
                if (k < MOCAP_POSE3D_POINTS) {
                    p->kp[k][0] = px, p->kp[k][1] = py, p->kp[k][2] = lm[k * 5 + 2] / PS * rw * W;
                    // visibility and presence are logits; MediaPipe's visibility
                    p->vis[k] = sigm(lm[k * 5 + 3]);
                    float wx = wd[k * 3], wy = wd[k * 3 + 1];
                    p->world[k][0] = cs * wx - sn * wy, p->world[k][1] = sn * wx + cs * wy, p->world[k][2] = wd[k * 3 + 2];
                } else if (k < MOCAP_POSE3D_POINTS + 2) {
                    p->align[k - MOCAP_POSE3D_POINTS][0] = px, p->align[k - MOCAP_POSE3D_POINTS][1] = py;
                }
            }
        }
        for (int k = 0; k < 5; k++) free(o[k].data);
        net->t[0] += t1 - t0, net->t[1] += tl_time_seconds() - t1;
    }
    return ok;
}

// MediaPipe's AlignmentPointsRects (target 90 degrees) and RectTransformation (x1.25, square long)
static void roi_from_align(float x0, float y0, float x1, float y1, MocapPose3DRoi* out) {
    float d = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
    float rot = 1.5707963f - atan2f(-(y1 - y0), x1 - x0);
    rot = rot - 6.2831853f * floorf((rot + 3.1415927f) / 6.2831853f);
    out->cx = x0, out->cy = y0, out->w = out->h = 2.0f * d * 1.25f, out->rot = rot;
}

void mocap_pose3d_roi_from_pose(const MocapPose3D* p, MocapPose3DRoi* out) {
    roi_from_align(p->align[0][0], p->align[0][1], p->align[1][0], p->align[1][1], out);
}

bool mocap_pose3d_roi_from_body(const MocapBody2D* b, MocapPose3DRoi* out) {
    // COCO-WholeBody: 5/6 shoulders, 11/12 hips; the body's 23 points (body and feet) for the circle
    const float th = 0.3f;
    if (b->conf[11] < th || b->conf[12] < th || b->conf[5] < th || b->conf[6] < th) return false;
    float hx = (b->kp[11][0] + b->kp[12][0]) * 0.5f, hy = (b->kp[11][1] + b->kp[12][1]) * 0.5f;
    float sx = (b->kp[5][0] + b->kp[6][0]) * 0.5f, sy = (b->kp[5][1] + b->kp[6][1]) * 0.5f;
    float ux = sx - hx, uy = sy - hy, ul = sqrtf(ux * ux + uy * uy);
    if (ul < 1e-3f) return false;
    ux /= ul, uy /= ul;
    float r = 0;
    for (int k = 0; k < 23; k++) {
        if (b->conf[k] < th) continue;
        float dx = b->kp[k][0] - hx, dy = b->kp[k][1] - hy;
        r = fmaxf(r, sqrtf(dx * dx + dy * dy));
    }
    r *= 1.1f; // MediaPipe's circle goes a little past the head and the feet
    roi_from_align(hx, hy, hx + ux * r, hy + uy * r, out);
    return true;
}

void mocap_pose3d_roi_from_box(const MocapBox* b, MocapPose3DRoi* out) {
    float w = b->x1 - b->x0, h = b->y1 - b->y0, s = w > h ? w : h;
    out->cx = (b->x0 + b->x1) * 0.5f, out->cy = (b->y0 + b->y1) * 0.5f, out->w = out->h = s * 1.1f, out->rot = 0;
}
