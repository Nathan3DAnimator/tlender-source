#include "mocap_mono_run.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <stdlib.h>

#include "mocap_models.h"
#include "platform.h"

bool mocap_mono_tracker_open(MocapMonoTracker* tr, int set, NnDevice device, bool with_3d, char* err, size_t cap) {
    memset(tr, 0, sizeof *tr);
    tr->det_every = 8;
    // the mirrored second pass: measured on real takes it neither cut the spins nor the error and doubled the 3D's time
    // (the facing check stays: pose_join with one guess)
    tr->flip_pass = false;
    // the 3D guess: BlazePose. RTMW3D only when asked (TLENDER_MONO_3D=rtmw3d, its model installed): measured on 20/11
    // it was worse as a prior, on the bench (bone directions 22-29 degrees off, the depth's sign right 52-66% of the
    // time; BlazePose 17-21 degrees, 71-86%) and on a real webcam take (the depth's sign flipped between frames in
    // 3-19% of the frames; BlazePose 0-2%)
    const char* pick = getenv("TLENDER_MONO_3D");
    const MocapModelInfo* r3 = mocap_model_find("body3d-rtmw3d-l");
    bool want3d = with_3d && pick && strstr(pick, "rtmw3d") && r3 && mocap_model_installed(r3);
    tr->nn = want3d ? mocap_nn_open(set, MOCAP_NN_BODY | MOCAP_NN_BODY3D, device, err, cap) : NULL;
    if (!tr->nn) want3d = false, tr->nn = mocap_nn_open(set, MOCAP_NN_BODY, device, err, cap);
    if (!tr->nn) return false;
    tr->body3d = want3d;
    if (with_3d && !want3d) {
        tr->p3 = mocap_pose3d_open(set, device, err, cap);
        if (!tr->p3) {
            mocap_mono_tracker_close(tr);
            return false;
        }
    }
    return true;
}

void mocap_mono_tracker_close(MocapMonoTracker* tr) {
    free(tr->flip_px), tr->flip_px = NULL, tr->flip_cap = 0;
    mocap_nn_close(tr->nn);
    mocap_pose3d_close(tr->p3);
    tr->nn = NULL, tr->p3 = NULL;
}

void mocap_mono_tracker_set_lens(MocapMonoTracker* tr, const MocapMonoLens* lens, float height) {
    if (lens) tr->lens = *lens;
    tr->height = height;
}

// The tracker's lens for a frame of w x h: the one given scaled to it, or 60 degrees across the width
static MocapMonoLens frame_lens(const MocapMonoTracker* tr, int w, int h) {
    MocapMonoLens L = tr->lens;
    if (L.fx > 0 && L.width > 0 && L.height > 0 && (L.width != w || L.height != h)) {
        float sx = (float)w / (float)L.width, sy = (float)h / (float)L.height;
        L.fx *= sx, L.fy *= sy, L.cx = (L.cx + 0.5f) * sx - 0.5f, L.cy = (L.cy + 0.5f) * sy - 0.5f;
    } else if (L.fx <= 0) {
        L.fx = L.fy = (float)w * 0.5f / tanf(30.0f * 3.14159265f / 180.0f);
        L.cx = (float)w * 0.5f - 0.5f, L.cy = (float)h * 0.5f - 0.5f;
    }
    L.width = w, L.height = h;
    return L;
}

// BlazePose's left and right points (each pair swaps when the image is mirrored)
static const int8_t k_bp_pairs[16][2] = { { 1, 4 }, { 2, 5 }, { 3, 6 }, { 7, 8 }, { 9, 10 }, { 11, 12 }, { 13, 14 }, { 15, 16 },
                                          { 17, 18 }, { 19, 20 }, { 21, 22 }, { 23, 24 }, { 25, 26 }, { 27, 28 }, { 29, 30 }, { 31, 32 } };

// The guess's torso facing in the camera's axes (x right, y down, z away): < 0 toward the camera. 0 when unknown.
static float pose_facing(const MocapPose3D* p) {
    const float *ls = p->world[11], *rs = p->world[12], *lh = p->world[23], *rh = p->world[24];
    float left[3], up[3];
    for (int k = 0; k < 3; k++) left[k] = ls[k] - rs[k], up[k] = 0.5f * (ls[k] + rs[k]) - 0.5f * (lh[k] + rh[k]);
    float fz = left[0] * up[1] - left[1] * up[0]; // (left x up).z
    float n = sqrtf(left[0] * left[0] + left[1] * left[1] + left[2] * left[2]) * sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    return n > 1e-9f ? fz / n : 0.0f;
}

// The 2D says the actor faces the camera: both eyes seen, the left one on the image's right by a good part of the
// shoulders' width (a profile or a back has them close or unseen)
static bool body_faces_camera(const MocapBody2D* b) {
    const float *le = b->kp[1], *re = b->kp[2], *ls = b->kp[5], *rs = b->kp[6];
    if (b->conf[1] < 0.3f || b->conf[2] < 0.3f || b->conf[0] < 0.3f) return false;
    float sw = fabsf(ls[0] - rs[0]);
    return le[0] - re[0] > fmaxf(4.0f, 0.12f * sw);
}

// The depth mirrored about the guess's mean depth (the same 2D, the torso turned to face the other way)
static void pose_reflect_depth(MocapPose3D* p) {
    float zc = 0;
    for (int i = 0; i < MOCAP_POSE3D_POINTS; i++) zc += p->world[i][2];
    zc /= MOCAP_POSE3D_POINTS;
    for (int i = 0; i < MOCAP_POSE3D_POINTS; i++) p->world[i][2] = 2.0f * zc - p->world[i][2], p->kp[i][2] = -p->kp[i][2];
}

// The second pass: the same region on the mirrored frame, its result mirrored back (x, the left and right points)
static bool pose_mirror_pass(MocapMonoTracker* tr, const MocapImage* img, const MocapPose3DRoi* roi, MocapPose3D* out, char* err, size_t cap) {
    size_t need = (size_t)img->w * img->h * 4;
    if (tr->flip_cap < need) {
        free(tr->flip_px);
        tr->flip_px = malloc(need);
        tr->flip_cap = tr->flip_px ? need : 0;
        if (!tr->flip_px) return false;
    }
    for (int y = 0; y < img->h; y++) {
        const uint8_t* src = img->px + (size_t)y * img->stride;
        uint8_t* dst = tr->flip_px + (size_t)y * img->w * 4;
        for (int x = 0; x < img->w; x++) {
            const uint8_t* s = src + (size_t)(img->w - 1 - x) * img->channels;
            uint8_t* d = dst + (size_t)x * 4;
            d[0] = s[0], d[1] = s[1], d[2] = s[2], d[3] = 255;
        }
    }
    MocapImage m = { tr->flip_px, img->w, img->h, img->w * 4, 4 };
    MocapPose3DRoi r = *roi;
    r.cx = (float)(img->w - 1) - r.cx, r.rot = -r.rot;
    MocapPose3D q;
    if (!mocap_pose3d_run(tr->p3, &m, NULL, &r, 1, &q, err, cap) || q.presence < 0.5f) return false;
    *out = q;
    for (int i = 0; i < MOCAP_POSE3D_POINTS; i++) out->kp[i][0] = (float)(img->w - 1) - q.kp[i][0], out->world[i][0] = -q.world[i][0];
    for (int k = 0; k < 16; k++) {
        int a = k_bp_pairs[k][0], b = k_bp_pairs[k][1];
        for (int c = 0; c < 3; c++) {
            float t = out->kp[a][c];
            out->kp[a][c] = out->kp[b][c], out->kp[b][c] = t;
            t = out->world[a][c];
            out->world[a][c] = out->world[b][c], out->world[b][c] = t;
        }
        float t = out->vis[a];
        out->vis[a] = out->vis[b], out->vis[b] = t;
    }
    return true;
}

// The two guesses joined (the mean of the ones that face as the 2D shows; none: the mean turned around)
static void pose_join(MocapMonoTracker* tr, MocapPose3D* a, const MocapPose3D* b, bool faces) {
    float fa = pose_facing(a), fb = b ? pose_facing(b) : 0.0f;
    bool oka = !faces || fa < 0.0f, okb = b && (!faces || fb < 0.0f);
    if (b && oka == okb) {
        for (int i = 0; i < MOCAP_POSE3D_POINTS; i++) {
            for (int c = 0; c < 3; c++) a->world[i][c] = 0.5f * (a->world[i][c] + b->world[i][c]), a->kp[i][c] = 0.5f * (a->kp[i][c] + b->kp[i][c]);
            a->vis[i] = 0.5f * (a->vis[i] + b->vis[i]);
        }
    } else if (b && okb) {
        MocapPose3DRoi roi = a->roi;
        float al[2][2];
        memcpy(al, a->align, sizeof al);
        *a = *b, a->roi = roi;
        memcpy(a->align, al, sizeof al); // the next frame's region stays the first pass's
    }
    if (faces && pose_facing(a) > 0.0f) {
        pose_reflect_depth(a);
        tr->facing_fixes++;
    }
}

static float box_iou(const MocapBox* a, const MocapBox* b) {
    float x0 = fmaxf(a->x0, b->x0), y0 = fmaxf(a->y0, b->y0), x1 = fminf(a->x1, b->x1), y1 = fminf(a->y1, b->y1);
    float in = fmaxf(0, x1 - x0) * fmaxf(0, y1 - y0);
    float u = (a->x1 - a->x0) * (a->y1 - a->y0) + (b->x1 - b->x0) * (b->y1 - b->y0) - in;
    return u > 0 ? in / u : 0;
}

bool mocap_mono_tracker_frame(MocapMonoTracker* tr, const MocapImage* img, float* obs, float* prior, char* err, size_t cap) {
    memset(obs, 0, sizeof(float) * MMP_COUNT * 3);
    if (prior) memset(prior, 0, sizeof(float) * MMP_COUNT * 4);
    tr->frames++;
    // the person: the detector now and then (the one that overlaps the last box most, else the biggest), else the box
    // the last body gives
    if (!tr->have_box || ++tr->since_det >= tr->det_every) {
        double t0 = tl_time_seconds();
        MocapBox boxes[16];
        int n = mocap_nn_detect(tr->nn, img, boxes, 16, err, cap);
        tr->sec_detect += tl_time_seconds() - t0;
        if (n < 0) return false;
        tr->since_det = 0;
        int best = -1;
        float bestv = -1;
        for (int i = 0; i < n; i++) {
            float v = tr->have_box ? box_iou(&boxes[i], &tr->box) : (boxes[i].x1 - boxes[i].x0) * (boxes[i].y1 - boxes[i].y0);
            if (v > bestv) bestv = v, best = i;
        }
        if (best >= 0 && (!tr->have_box || bestv > 0.1f)) tr->box = boxes[best], tr->have_box = true;
        else if (best >= 0 && n > 0) tr->box = boxes[0], tr->have_box = true;
        else tr->have_box = false;
    }
    tr->have_body = tr->have_pose = tr->have_b3 = false;
    if (!tr->have_box) return true;
    MocapBox used = tr->box;
    double t0 = tl_time_seconds();
    if (!mocap_nn_body(tr->nn, img, NULL, &used, 1, &tr->body, err, cap)) return false;
    tr->sec_body += tl_time_seconds() - t0;
    tr->have_body = true;
    MocapBox next;
    if (mocap_box_from_body(&tr->body, img->w, img->h, &next)) tr->box = next;
    else tr->have_box = false;
    if (tr->body3d) { // RTMW3D on the same crop: the 2D stays RTMW's (TLENDER_MONO_2D=3d: the 3D network's), the depths
        t0 = tl_time_seconds();
        if (!mocap_nn_body3d(tr->nn, img, NULL, &used, 1, &tr->b3, err, cap)) return false;
        tr->have_b3 = true;
        tr->sec_3d += tl_time_seconds() - t0;
        const char* two = getenv("TLENDER_MONO_2D");
        if (two && strstr(two, "3d")) {
            memcpy(tr->body.kp, tr->b3.kp, sizeof tr->body.kp);
            memcpy(tr->body.conf, tr->b3.conf, sizeof tr->body.conf);
        }
        mocap_mono_frame_from_nn(&tr->body, NULL, 0.3f, obs, prior);
        if (prior) {
            MocapMonoLens L = frame_lens(tr, img->w, img->h);
            mocap_mono_prior_from_body3d(&tr->b3, &L, tr->height, 0.3f, prior);
            if (body_faces_camera(&tr->body) && mocap_mono_prior_facing(prior) > 0.0f) mocap_mono_prior_reflect(prior), tr->facing_fixes++;
        }
        return true;
    }
    if (tr->p3) {
        MocapPose3DRoi roi;
        if (mocap_pose3d_roi_from_body(&tr->body, &roi)) {
            t0 = tl_time_seconds();
            if (!mocap_pose3d_run(tr->p3, img, NULL, &roi, 1, &tr->pose, err, cap)) return false;
            tr->have_pose = tr->pose.presence > 0.5f;
            if (tr->have_pose) {
                bool faces = body_faces_camera(&tr->body);
                MocapPose3D second;
                bool two = tr->flip_pass && pose_mirror_pass(tr, img, &roi, &second, err, cap);
                tr->flip_frames += two;
                pose_join(tr, &tr->pose, two ? &second : NULL, faces);
            }
            tr->sec_3d += tl_time_seconds() - t0;
        }
    }
    mocap_mono_frame_from_nn(&tr->body, tr->have_pose ? &tr->pose : NULL, 0.3f, obs, prior);
    return true;
}
