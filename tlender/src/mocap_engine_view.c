// The Mocap tab's camera preview (mocap_engine_view.h, plan RG4).
#include "mocap_engine_view.h"
#include "i18n.h"
#include "io_json.h"
#include "io_npy.h"
#include "platform.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mev_camera_free(MevCamera* c) {
    if (!c) return;
    free(c->w2c);
    memset(c, 0, sizeof *c);
}

static char* read_all(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n > 0 && n < (256l << 20) ? malloc((size_t)n + 1) : NULL;
    if (t && fread(t, 1, (size_t)n, f) == (size_t)n) t[n] = 0, *len = (size_t)n;
    else free(t), t = NULL;
    fclose(f);
    return t;
}

bool mev_camera_load(const char* path, MevCamera* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (cap) err[0] = 0;
    size_t len = 0;
    char* text = read_all(path, &len);
    if (!text) {
        snprintf(err, cap, TR("Sem a câmera do RGB MoCap (%s)."), path);
        return false;
    }
    JsonDoc d;
    char jerr[128];
    bool ok = json_parse(text, len, &d, jerr, sizeof jerr);
    free(text);
    if (!ok) {
        snprintf(err, cap, "%s: %s", path, jerr);
        return false;
    }
    const JsonValue* c = json_at(json_get(&d.root, "cameras"), 0);
    const JsonValue* K = json_get(c, "K");
    const JsonValue* size = json_get(c, "size");
    const JsonValue* mats = json_get(c, "matrices");
    out->count = (int)json_len(mats);
    ok = c && json_len(K) == 3 && json_len(size) == 2 && out->count > 0;
    if (ok) {
        out->fx = (float)json_num(json_at(json_at(K, 0), 0), 0), out->cx = (float)json_num(json_at(json_at(K, 0), 2), 0);
        out->fy = (float)json_num(json_at(json_at(K, 1), 1), 0), out->cy = (float)json_num(json_at(json_at(K, 1), 2), 0);
        out->width = (int)lround(json_num(json_at(size, 0), 0)), out->height = (int)lround(json_num(json_at(size, 1), 0));
        out->start = json_get_num(c, "start", 0), out->fps = json_get_num(c, "fps", 30);
        out->still = json_get_bool(&d.root, "static_camera", out->count == 1);
        snprintf(out->note, sizeof out->note, "%s", json_get_str(&d.root, "note", ""));
        out->w2c = malloc(sizeof(float) * 16 * (size_t)out->count);
        ok = out->w2c && out->fx > 0 && out->fy > 0 && out->width > 0 && out->height > 0;
        for (int i = 0; ok && i < out->count; i++) {
            const JsonValue* m = json_at(mats, (size_t)i);
            ok = json_len(m) == 4;
            for (int r = 0; ok && r < 4; r++)
                for (int k = 0; k < 4; k++) out->w2c[i * 16 + r * 4 + k] = (float)json_num(json_at(json_at(m, (size_t)r), (size_t)k), 0);
        }
    }
    json_free(&d);
    if (!ok) {
        mev_camera_free(out);
        snprintf(err, cap, TR("%s não é uma câmera do RGB MoCap."), path);
    }
    return ok;
}

void mev_camera_from_fit(const MefFit* f, MevCamera* out) {
    memset(out, 0, sizeof *out);
    out->fx = f->cam.fx, out->fy = f->cam.fy, out->cx = f->cam.cx, out->cy = f->cam.cy;
    out->width = f->cam.width, out->height = f->cam.height;
    out->count = 1, out->still = true, out->fps = f->fps;
    out->w2c = calloc(16, sizeof(float));
    if (!out->w2c) {
        out->count = 0;
        return;
    }
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) out->w2c[r * 4 + c] = f->cam.R[r * 3 + c];
        out->w2c[r * 4 + 3] = f->cam.t[r];
    }
    out->w2c[15] = 1;
    snprintf(out->note, sizeof out->note, "%s", TR("Câmera parada do ajuste à imagem."));
}

void mev_free(MocapEngineView* v) {
    if (!v) return;
    mocap_rig_motion_free(&v->rig);
    mev_camera_free(&v->cam);
    free(v->boxes), free(v->observed);
    memset(v, 0, sizeof *v);
}

void mev_set(MocapEngineView* v, const char* project, const char* kind, const MocapRigMotion* rig, const MefFit* fit) {
    mev_free(v);
    snprintf(v->project, sizeof v->project, "%s", project ? project : "");
    snprintf(v->kind, sizeof v->kind, "%s", kind ? kind : "");
    if (rig && rig->world && rig->frames > 0) {
        v->rig = *rig;
        size_t n = (size_t)rig->frames * (size_t)rig->bones * 16;
        v->rig.world = malloc(sizeof(float) * n);
        if (v->rig.world) memcpy(v->rig.world, rig->world, sizeof(float) * n), v->have_rig = true;
        else memset(&v->rig, 0, sizeof v->rig);
    }
    char err[512] = "", path[1200];
    if (fit && fit->moves) {
        mev_camera_from_fit(fit, &v->cam);
        v->have_cam = v->cam.count > 0, v->fitted = true;
    } else {
        snprintf(path, sizeof path, "%s/tlender_camera.json", v->project);
        v->have_cam = mev_camera_load(path, &v->cam, err, sizeof err);
        if (!v->have_cam) snprintf(v->note, sizeof v->note, "%s", err);
    }
    // the tracking boxes (RGB MoCap's tracking.npz)
    snprintf(path, sizeof path, "%s/tracking.npz", v->project);
    TlNpz z;
    if (v->project[0] && npz_read_file(path, &z, err, sizeof err)) {
        const TlNpy* B = npz_get(&z, "boxes");
        const TlNpy* O = npz_get(&z, "observed");
        if (B && B->ndim == 2 && B->shape[1] == 4 && B->shape[0] > 0) {
            v->nboxes = (int)B->shape[0];
            v->boxes = malloc(sizeof(float) * 4 * (size_t)v->nboxes);
            v->observed = malloc((size_t)v->nboxes);
            if (v->boxes && v->observed) {
                memcpy(v->boxes, B->data, sizeof(float) * 4 * (size_t)v->nboxes);
                for (int i = 0; i < v->nboxes; i++) v->observed[i] = O && O->count > (size_t)i ? O->data[i] != 0 : 1;
            } else {
                free(v->boxes), free(v->observed);
                v->boxes = NULL, v->observed = NULL, v->nboxes = 0;
            }
        }
        npz_free(&z);
    }
}

bool mev_camera_at(const MocapEngineView* v, int frame, float w2c[16]) {
    if (!v->have_cam || v->cam.count <= 0) return false;
    int i = v->cam.count == 1 ? 0 : frame; // a path: one per result frame (camera_tracks.at at the frame's time)
    if (v->cam.count > 1 && (i < 0 || i >= v->cam.count)) return false;
    memcpy(w2c, v->cam.w2c + (size_t)i * 16, sizeof(float) * 16);
    return true;
}

static void to_cam(const float M[16], const float X[3], float o[3]) {
    for (int r = 0; r < 3; r++) o[r] = M[r * 4] * X[0] + M[r * 4 + 1] * X[1] + M[r * 4 + 2] * X[2] + M[r * 4 + 3];
}

bool mev_project_point(const MocapEngineView* v, int frame, const float X[3], float uv[2]) {
    float M[16], c[3];
    if (!mev_camera_at(v, frame, M)) return false;
    to_cam(M, X, c);
    if (c[2] <= 0.03f) return false;
    uv[0] = v->cam.fx * c[0] / c[2] + v->cam.cx, uv[1] = v->cam.fy * c[1] / c[2] + v->cam.cy;
    return true;
}

// A segment in the camera's axes clipped at the near plane (3 cm, camera_ui.py), then projected
static bool seg_project(const MevCamera* cam, float a[3], float b[3], float* out) {
    const float n = 0.03f;
    if (!isfinite(a[0] + a[1] + a[2] + b[0] + b[1] + b[2]) || fmaxf(a[2], b[2]) <= n) return false;
    if (a[2] < n) {
        float s = (n - a[2]) / (b[2] - a[2]);
        for (int k = 0; k < 3; k++) a[k] += (b[k] - a[k]) * s;
    }
    if (b[2] < n) {
        float s = (n - b[2]) / (a[2] - b[2]);
        for (int k = 0; k < 3; k++) b[k] += (a[k] - b[k]) * s;
    }
    out[0] = cam->fx * a[0] / a[2] + cam->cx, out[1] = cam->fy * a[1] / a[2] + cam->cy;
    out[2] = cam->fx * b[0] / b[2] + cam->cx, out[3] = cam->fy * b[1] / b[2] + cam->cy;
    return true;
}

int mev_project_bones(const MocapEngineView* v, int frame, float* seg, int cap) {
    if (!v->have_rig || frame < 0 || frame >= v->rig.frames) return 0;
    float M[16];
    if (!mev_camera_at(v, frame, M)) return 0;
    const MocapRigMotion* r = &v->rig;
    int n = 0;
    for (int j = 0; j < r->bones && n < cap; j++) {
        const float* W = r->world + ((size_t)frame * (size_t)r->bones + (size_t)j) * 16;
        float head[3] = { W[3], W[7], W[11] }, a[3], b[3];
        int p = r->parents[j];
        if (p >= 0) {
            const float* P = r->world + ((size_t)frame * (size_t)r->bones + (size_t)p) * 16;
            float ph[3] = { P[3], P[7], P[11] };
            to_cam(M, ph, a), to_cam(M, head, b);
            if (seg_project(&v->cam, a, b, seg + (size_t)n * 4)) n++;
        }
        bool leaf = true;
        for (int c = j + 1; c < r->bones && leaf; c++) leaf = r->parents[c] != j;
        if (leaf && n < cap) { // the tip: the bone's axes (rotation x display) times its tip offset
            float R[9], D[9], A[9], tip[3];
            for (int i = 0; i < 3; i++)
                for (int k = 0; k < 3; k++) R[i * 3 + k] = W[i * 4 + k];
            memcpy(D, r->display[j], sizeof D);
            for (int i = 0; i < 3; i++)
                for (int k = 0; k < 3; k++) A[i * 3 + k] = R[i * 3] * D[k] + R[i * 3 + 1] * D[3 + k] + R[i * 3 + 2] * D[6 + k];
            for (int i = 0; i < 3; i++) tip[i] = head[i] + A[i * 3] * r->tip[j][0] + A[i * 3 + 1] * r->tip[j][1] + A[i * 3 + 2] * r->tip[j][2];
            to_cam(M, head, a), to_cam(M, tip, b);
            if (seg_project(&v->cam, a, b, seg + (size_t)n * 4)) n++;
        }
    }
    return n;
}

bool mev_box_at(const MocapEngineView* v, int frame, float box[4], bool* seen) {
    if (!v->boxes || frame < 0 || frame >= v->nboxes) return false;
    memcpy(box, v->boxes + (size_t)frame * 4, sizeof(float) * 4);
    if (seen) *seen = v->observed ? v->observed[frame] != 0 : true;
    return isfinite(box[0] + box[1] + box[2] + box[3]) && box[2] > box[0] && box[3] > box[1];
}

// RGB MoCap's axes (Y up) -> Tlender's (Z up): (x, y, z) -> (x, -z, y)
static void to_tl(const float v[3], float o[3]) { o[0] = v[0], o[1] = -v[2], o[2] = v[1]; }

void mev_camera_world_tl(const float w2c[16], float out[16]) {
    // camera -> world = R^T; Blender's camera axes in OpenCV's: x = x, y = -y, z = -z
    float col[3][3], C[3];
    for (int k = 0; k < 3; k++) {
        col[0][k] = w2c[0 * 4 + k];
        col[1][k] = -w2c[1 * 4 + k];
        col[2][k] = -w2c[2 * 4 + k];
        C[k] = -(w2c[0 * 4 + k] * w2c[3] + w2c[1 * 4 + k] * w2c[7] + w2c[2 * 4 + k] * w2c[11]);
    }
    memset(out, 0, sizeof(float) * 16);
    for (int c = 0; c < 3; c++) to_tl(col[c], &out[c * 4]);
    to_tl(C, &out[12]);
    out[15] = 1;
}

void mev_camera_lens_tl(const MevCamera* c, float* lens_mm, float* shift_x, float* shift_y) {
    float side = (float)(c->width > c->height ? c->width : c->height);
    float f = c->width >= c->height ? c->fx : c->fy;
    *lens_mm = side > 0 ? f * 36.0f / side : 50.0f;
    // Blender's shift moves the frame: the optical center right of the middle is a shift to the left
    *shift_x = side > 0 ? (c->width * 0.5f - c->cx) / side : 0.0f;
    *shift_y = side > 0 ? (c->cy - c->height * 0.5f) / side : 0.0f;
}
