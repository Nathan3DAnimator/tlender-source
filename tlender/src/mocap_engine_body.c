// The "Boneco 3D" of the mocap result (mocap_engine_body.h).
#include "mocap_engine_body.h"
#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "io_json.h"
#include "io_npy.h"
#include "material.h"
#include "math3d.h"
#include "mesh.h"
#include "mocap_bench.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "rig.h"
#include "scene.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_FLOATS 1389 // mocap/mesh_data.py FRAME_FLOATS: 55*16 + 54*9 + 20 + 3
#define POSE_FEATURES 486
#define BLOCK 256         // vertices per parallel item

// mocap/rig_mesh.py JOINT_SOURCE: the SMPL-X joint of each of the 52 export bones (22 body, then the fingers)
static const int JOINT_SOURCE[52] = { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17,
                                      18, 19, 20, 21, 37, 38, 39, 25, 26, 27, 28, 29, 30, 34, 35, 36, 31, 32,
                                      33, 52, 53, 54, 40, 41, 42, 43, 44, 45, 49, 50, 51, 46, 47, 48 };

// --- Files ------------------------------------------------------------------------------------------------------------
static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n > 0 && n < (64l << 20) ? (char*)malloc((size_t)n + 1) : NULL;
    if (t && fread(t, 1, (size_t)n, f) == (size_t)n) {
        t[n] = 0;
        *len = (size_t)n;
    } else {
        free(t);
        t = NULL;
    }
    fclose(f);
    return t;
}

static bool read_json(const char* path, JsonDoc* d, char* err, size_t cap) {
    size_t len = 0;
    char* text = read_text(path, &len);
    if (!text) {
        snprintf(err, cap, TR("Falta %s."), path);
        return false;
    }
    char jerr[256];
    bool ok = json_parse(text, len, d, jerr, sizeof jerr);
    free(text);
    if (!ok) snprintf(err, cap, "%s: %s", path, jerr);
    return ok;
}

static bool plain_name(const char* s) { return s && s[0] && !strchr(s, '/') && !strchr(s, '\\') && strcmp(s, "..") && strcmp(s, "."); }

static bool exists(const char* path) {
    int64_t size, mtime;
    return tl_file_info(path, &size, &mtime);
}

// A model file the json names by its absolute path (RGB MoCap keeps model installations where they are): when it moved,
// the same file name under models/body_models/<folder> of a folder above the project (the engine's home).
static void resolve_model(const char* project, const char* recorded, const char* folder, char* out, size_t cap) {
    snprintf(out, cap, "%s", recorded);
    if (exists(out)) return;
    const char* base = recorded;
    for (const char* p = recorded; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", project);
    for (int up = 0; up < 8; up++) {
        char* cut = NULL;
        for (char* p = dir; *p; p++)
            if (*p == '/' || *p == '\\') cut = p;
        if (!cut) break;
        *cut = 0;
        snprintf(out, cap, "%s/models/body_models/%s/%s", dir, folder, base);
        if (exists(out)) return;
    }
    snprintf(out, cap, "%s", recorded);
}

static float* take_npy(TlNpy* a) {
    float* d = a->data;
    a->data = NULL;
    return d;
}

// An entry of an npz taken out of it (owned by the caller), with its shape checked: d[i] < 0 any
static float* npz_take(TlNpz* z, const char* name, int ndim, long long d0, long long d1, long long d2, long long* shape0) {
    for (int i = 0; i < z->count; i++) {
        if (strcmp(z->names[i], name)) continue;
        TlNpy* a = &z->arrays[i];
        if (!a->data || a->ndim != ndim) return NULL;
        long long d[3] = { d0, d1, d2 };
        for (int k = 0; k < ndim && k < 3; k++)
            if (d[k] >= 0 && a->shape[k] != d[k]) return NULL;
        if (shape0) *shape0 = a->shape[0];
        return take_npy(a);
    }
    return NULL;
}

void mocap_body_source_free(MocapBodySource* b) {
    if (!b) return;
    free(b->tri);
    if (b->topology == 1) free(b->weights); // SMPL-X's point into packed
    free(b->packed);
    free(b->bind_vertices);
    free(b->display);
    free(b->source);
    free(b->surface);
    memset(b, 0, sizeof *b);
}

static uint32_t* faces_from(float* f, long long n, int verts) {
    uint32_t* t = (uint32_t*)malloc((size_t)n * 3 * sizeof *t);
    if (!t) return NULL;
    for (long long i = 0; i < n * 3; i++) {
        float v = f[i];
        if (!(v >= 0 && v < (float)verts)) {
            free(t);
            return NULL;
        }
        t[i] = (uint32_t)v;
    }
    return t;
}

static bool load_smplx(const char* project, const char* kind, JsonDoc* mix, const MocapRigMotion* m, MocapBodySource* b, char* err, size_t cap) {
    const char* bind_file = json_get_str(&mix->root, "display_binding_file", "");
    const char* disp_file = json_get_str(&mix->root, "display_mesh_file", "");
    if (!plain_name(bind_file) || !plain_name(disp_file)) {
        snprintf(err, cap, "%s", TR("O resultado não tem a malha do corpo ligada aos ossos (prepare a prévia de novo no RGB MoCap atual)."));
        return false;
    }
    char path[2048], bind_path[2048], disp_path[2048];
    snprintf(bind_path, sizeof bind_path, "%s/%s", project, bind_file);
    snprintf(disp_path, sizeof disp_path, "%s/%s", project, disp_file);
    // the LBS asset of the body model (mocap/mesh_data.py prepare_mesh_preview), named by <kind>_mesh.json
    snprintf(path, sizeof path, "%s/%s_mesh.json", project, kind);
    JsonDoc md;
    if (!read_json(path, &md, err, cap)) return false;
    char asset_rec[1024], source_file[256];
    snprintf(asset_rec, sizeof asset_rec, "%s", json_get_str(&md.root, "asset", ""));
    snprintf(source_file, sizeof source_file, "%s", json_get_str(&md.root, "frames_file", ""));
    json_free(&md);
    if (!asset_rec[0]) {
        snprintf(err, cap, TR("%s não diz onde está a malha do modelo do corpo."), path);
        return false;
    }
    if (asset_rec[0] == '/' || asset_rec[0] == '\\' || (asset_rec[0] && asset_rec[1] == ':')) resolve_model(project, asset_rec, "smplx", b->asset_path, sizeof b->asset_path);
    else snprintf(b->asset_path, sizeof b->asset_path, "%s/%s", project, asset_rec);
    TlNpz z;
    if (!npz_read_file(b->asset_path, &z, err, cap)) return false;
    const TlNpy* vc = npz_get(&z, "vertex_count");
    int n = vc && vc->count == 1 ? (int)vc->data[0] : 0;
    long long nf = 0;
    float* faces = n > 0 ? npz_take(&z, "faces", 2, -1, 3, -1, &nf) : NULL;
    long long pc = 0;
    b->packed = n > 0 ? npz_take(&z, "packed", 1, (long long)n * 1576, -1, -1, &pc) : NULL;
    npz_free(&z);
    if (!faces || !b->packed) {
        free(faces);
        snprintf(err, cap, TR("%s não é a malha do modelo do corpo do RGB MoCap."), b->asset_path);
        return false;
    }
    b->packed_count = (size_t)pc;
    b->verts = n;
    b->faces = (int)nf;
    b->tri = faces_from(faces, nf, n);
    free(faces);
    if (!b->tri) {
        snprintf(err, cap, TR("%s: faces inválidas."), b->asset_path);
        return false;
    }
    b->joints = 55;
    b->weights = b->packed + (size_t)n * 3 * 507;
    // the canonical binding of the export bones
    if (!npz_read_file(bind_path, &z, err, cap)) return false;
    b->bind_vertices = npz_take(&z, "vertices", 2, n, 3, -1, NULL);
    float* frames = npz_take(&z, "frames", 3, 55, 3, 3, NULL);
    npz_free(&z);
    if (!b->bind_vertices || !frames) {
        free(frames);
        snprintf(err, cap, TR("%s não tem a ligação da malha aos ossos."), bind_path);
        return false;
    }
    memcpy(b->bind_frames, frames, sizeof b->bind_frames);
    free(frames);
    TlNpy a;
    if (!npy_read_file(disp_path, &a, err, cap)) return false;
    if (a.ndim != 2 || a.shape[1] != FRAME_FLOATS || a.shape[0] != m->frames) {
        snprintf(err, cap, TR("%s não tem um quadro para cada quadro do esqueleto."), disp_path);
        npy_free(&a);
        return false;
    }
    b->frames = (int)a.shape[0];
    b->display = take_npy(&a);
    // the source surface (optional: only measured)
    if (plain_name(source_file)) {
        snprintf(path, sizeof path, "%s/%s", project, source_file);
        if (npy_read_file(path, &a, err, cap)) {
            if (a.ndim == 2 && a.shape[1] == FRAME_FLOATS) {
                b->source_frames = (int)a.shape[0];
                b->source = take_npy(&a);
            }
            npy_free(&a);
        }
        err[0] = 0;
    }
    for (int j = 0; j < 52; j++) b->column_of[j] = JOINT_SOURCE[j];
    return true;
}

static bool load_smplh(const char* project, JsonDoc* mix, const MocapRigMotion* m, MocapBodySource* b, char* err, size_t cap) {
    const char* raw_file = json_get_str(&mix->root, "raw_file", "");
    const char* raw_asset = json_get_str(&mix->root, "raw_asset", "");
    char model[1024];
    snprintf(model, sizeof model, "%s", json_get_str(&mix->root, "model_path", ""));
    if (!plain_name(raw_file) || !plain_name(raw_asset) || !model[0]) {
        snprintf(err, cap, "%s", TR("O resultado não tem a superfície do corpo."));
        return false;
    }
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", project, raw_asset);
    TlNpz z;
    if (!npz_read_file(path, &z, err, cap)) return false;
    const TlNpy* vc = npz_get(&z, "vertex_count");
    int n = vc && vc->count == 1 ? (int)vc->data[0] : 0;
    long long nf = 0;
    float* faces = n > 0 ? npz_take(&z, "faces", 2, -1, 3, -1, &nf) : NULL;
    npz_free(&z);
    b->verts = n;
    b->faces = (int)nf;
    b->tri = faces ? faces_from(faces, nf, n) : NULL;
    free(faces);
    if (!b->tri) {
        snprintf(err, cap, TR("%s não tem as faces da superfície."), path);
        return false;
    }
    resolve_model(project, model, "smplh/neutral", b->asset_path, sizeof b->asset_path);
    if (!npz_read_file(b->asset_path, &z, err, cap)) return false;
    b->weights = npz_take(&z, "weights", 2, n, 52, -1, NULL);
    npz_free(&z);
    if (!b->weights) {
        snprintf(err, cap, TR("%s não tem os pesos do SMPL-H para %d vértices."), b->asset_path, n);
        return false;
    }
    b->joints = 52;
    snprintf(path, sizeof path, "%s/%s", project, raw_file);
    TlNpy a;
    if (!npy_read_file(path, &a, err, cap)) return false;
    if (a.ndim != 3 || a.shape[1] != n || a.shape[2] != 3 || a.shape[0] != m->frames) {
        snprintf(err, cap, TR("%s não tem um quadro para cada quadro do esqueleto."), path);
        npy_free(&a);
        return false;
    }
    b->frames = (int)a.shape[0];
    b->surface = take_npy(&a);
    for (int j = 0; j < 52; j++) b->column_of[j] = j < 22 ? j : JOINT_SOURCE[j] - 3; // SMPL-H: no jaw and eyes
    return true;
}

bool mocap_body_source_load(const char* project, const char* kind, const MocapRigMotion* m, MocapBodySource* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (cap) err[0] = 0;
    if (!m || m->bones != 52) {
        snprintf(err, cap, "%s", TR("O boneco precisa do esqueleto Humanoid52 do RGB MoCap."));
        return false;
    }
    char path[2048];
    snprintf(path, sizeof path, "%s/%s_mixamo.json", project, kind);
    JsonDoc mix;
    if (!read_json(path, &mix, err, cap)) return false;
    bool smplh = !strcmp(json_get_str(&mix.root, "representation", ""), "smplh");
    out->bones = 52;
    for (int j = 0; j < 52; j++) snprintf(out->names[j], sizeof out->names[j], "%s", m->names[j]);
    out->topology = smplh ? 1 : 0;
    bool ok = smplh ? load_smplh(project, &mix, m, out, err, cap) : load_smplx(project, kind, &mix, m, out, err, cap);
    json_free(&mix);
    if (!ok) mocap_body_source_free(out);
    return ok;
}

// --- RGB MoCap's surface ----------------------------------------------------------------------------------------------
typedef struct RefJob {
    const MocapBodySource* b;
    const float* frame;
    float* out;
    bool source; // mesh_data.reference_vertices (the source surface) instead of rig_mesh's
} RefJob;

static void ref_block(void* arg, int item) {
    const RefJob* j = (const RefJob*)arg;
    const MocapBodySource* b = j->b;
    int v0 = item * BLOCK, v1 = v0 + BLOCK < b->verts ? v0 + BLOCK : b->verts, cnt = v1 - v0;
    size_t n3 = (size_t)b->verts * 3;
    const float* fr = j->frame;
    float delta[BLOCK * 3];
    // pose correctives (and the shapes of the source surface): rows of n3 floats
    if (j->source) memcpy(delta, b->packed + (size_t)v0 * 3, sizeof(float) * (size_t)cnt * 3);
    else memset(delta, 0, sizeof(float) * (size_t)cnt * 3);
    if (j->source)
        for (int k = 0; k < 20; k++) {
            float c = fr[1366 + k];
            if (c == 0.0f) continue;
            const float* row = b->packed + n3 * (size_t)(1 + k) + (size_t)v0 * 3;
            for (int i = 0; i < cnt * 3; i++) delta[i] += c * row[i];
        }
    const float* pose = b->packed + n3 * 21;
    for (int k = 0; k < POSE_FEATURES; k++) {
        float c = fr[880 + k];
        if (c == 0.0f) continue;
        const float* row = pose + n3 * (size_t)k + (size_t)v0 * 3;
        for (int i = 0; i < cnt * 3; i++) delta[i] += c * row[i];
    }
    for (int v = v0; v < v1; v++) {
        const float* w = b->weights + (size_t)v * 55;
        double T[12] = { 0 }, P[9] = { 0 };
        for (int q = 0; q < 55; q++) {
            float wq = w[q];
            if (wq == 0.0f) continue;
            const float* M = fr + q * 16;
            for (int e = 0; e < 12; e++) T[e] += (double)wq * M[e];
            if (!j->source)
                for (int e = 0; e < 9; e++) P[e] += (double)wq * b->bind_frames[q][e];
        }
        const float* d = delta + (size_t)(v - v0) * 3;
        double p[3];
        if (j->source) p[0] = d[0], p[1] = d[1], p[2] = d[2];
        else {
            const float* bv = b->bind_vertices + (size_t)v * 3;
            for (int r = 0; r < 3; r++) p[r] = bv[r] + P[r * 3] * d[0] + P[r * 3 + 1] * d[1] + P[r * 3 + 2] * d[2];
        }
        float* o = j->out + (size_t)v * 3;
        for (int r = 0; r < 3; r++) {
            double x = T[r * 4] * p[0] + T[r * 4 + 1] * p[1] + T[r * 4 + 2] * p[2] + T[r * 4 + 3];
            if (j->source) x += fr[1386 + r];
            o[r] = (float)x;
        }
    }
}

void mocap_body_reference(const MocapBodySource* b, int frame, float* out) {
    if (frame < 0) frame = 0;
    if (frame >= b->frames) frame = b->frames - 1;
    if (b->topology == 1) {
        memcpy(out, b->surface + (size_t)frame * b->verts * 3, sizeof(float) * (size_t)b->verts * 3);
        return;
    }
    RefJob j = { b, b->display + (size_t)frame * FRAME_FLOATS, out, false };
    tl_parallel_for((b->verts + BLOCK - 1) / BLOCK, ref_block, &j);
}

bool mocap_body_source_surface(const MocapBodySource* b, int frame, float* out) {
    if (b->topology == 1) {
        mocap_body_reference(b, frame, out);
        return true;
    }
    if (!b->source || frame < 0 || frame >= b->source_frames) return false;
    RefJob j = { b, b->source + (size_t)frame * FRAME_FLOATS, out, true };
    tl_parallel_for((b->verts + BLOCK - 1) / BLOCK, ref_block, &j);
    return true;
}

// --- The bones' deformation -------------------------------------------------------------------------------------------
bool mocap_body_rig_deform(void* user, int frame, float (*out)[16]) {
    const MocapRigMotion* m = (const MocapRigMotion*)user;
    if (!m || frame < 0 || frame >= m->frames) return false;
    for (int j = 0; j < m->bones && j < 52; j++) {
        const float* W = m->world + ((size_t)frame * (size_t)m->bones + (size_t)j) * 16;
        // pose: the frame's rotation x the display frame (the bone's axes), its position; rest: the FBX bind
        float R[9], D[9];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) {
                R[r * 3 + c] = W[r * 4 + c];
                D[r * 3 + c] = m->display[j][r * 3 + c];
            }
        double RD[9], RDRf[9];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) RD[r * 3 + c] = (double)R[r * 3] * D[c] + (double)R[r * 3 + 1] * D[3 + c] + (double)R[r * 3 + 2] * D[6 + c];
        const float* Rf = m->rest_frames[j];
        for (int r = 0; r < 3; r++) // RD x Rf^T
            for (int c = 0; c < 3; c++) RDRf[r * 3 + c] = RD[r * 3] * Rf[c * 3] + RD[r * 3 + 1] * Rf[c * 3 + 1] + RD[r * 3 + 2] * Rf[c * 3 + 2];
        float* o = out[j];
        const float* h = m->rest[j];
        for (int r = 0; r < 3; r++) {
            o[r * 4] = (float)RDRf[r * 3], o[r * 4 + 1] = (float)RDRf[r * 3 + 1], o[r * 4 + 2] = (float)RDRf[r * 3 + 2];
            o[r * 4 + 3] = (float)(W[r * 4 + 3] - (RDRf[r * 3] * h[0] + RDRf[r * 3 + 1] * h[1] + RDRf[r * 3 + 2] * h[2]));
        }
        o[12] = o[13] = o[14] = 0, o[15] = 1;
    }
    return true;
}

// --- The fit ----------------------------------------------------------------------------------------------------------
void mocap_body_free(MocapBody* b) {
    if (!b) return;
    free(b->rest);
    free(b->tri);
    free(b->infl_count);
    free(b->infl_bone);
    free(b->infl_w);
    memset(b, 0, sizeof *b);
}

static void make_influences(const MocapBodySource* src, MocapBody* b) {
    for (int v = 0; v < src->verts; v++) {
        const float* w = src->weights + (size_t)v * src->joints;
        float bw[52];
        for (int j = 0; j < 52; j++) bw[j] = src->column_of[j] >= 0 ? w[src->column_of[j]] : 0.0f;
        if (src->joints == 55) bw[15] += w[22] + w[23] + w[24]; // jaw and eyes: rigid with the head (rig_mesh.mesh_frames)
        int n = 0;
        uint8_t* ib = b->infl_bone[v];
        float* iw = b->infl_w[v];
        for (int j = 0; j < 52; j++) {
            if (!(bw[j] > 1e-7f)) continue;
            if (n < MOCAP_BODY_MAX_INFL) {
                ib[n] = (uint8_t)j, iw[n] = bw[j], n++;
                continue;
            }
            int lo = 0; // full: the smallest gives its place
            for (int k = 1; k < n; k++)
                if (iw[k] < iw[lo]) lo = k;
            if (bw[j] > iw[lo]) ib[lo] = (uint8_t)j, iw[lo] = bw[j];
        }
        b->infl_count[v] = (uint8_t)n;
    }
}

typedef struct FitJob {
    const MocapBody* b;
    const float (*M)[16];
    const float* y;
    double* AtA; // verts x 6 (xx xy xz yy yz zz)
    double* Atb; // verts x 3
} FitJob;

static void blend(const MocapBody* b, int v, const float (*M)[16], double A[12]) {
    memset(A, 0, sizeof(double) * 12);
    for (int k = 0; k < b->infl_count[v]; k++) {
        const float* m = M[b->infl_bone[v][k]];
        double w = b->infl_w[v][k];
        for (int e = 0; e < 12; e++) A[e] += w * m[e];
    }
}

static void fit_block(void* arg, int item) {
    const FitJob* j = (const FitJob*)arg;
    const MocapBody* b = j->b;
    int v0 = item * BLOCK, v1 = v0 + BLOCK < b->verts ? v0 + BLOCK : b->verts;
    for (int v = v0; v < v1; v++) {
        double A[12];
        blend(b, v, j->M, A);
        const float* y = j->y + (size_t)v * 3;
        double r[3] = { y[0] - A[3], y[1] - A[7], y[2] - A[11] };
        double* G = j->AtA + (size_t)v * 6;
        double* g = j->Atb + (size_t)v * 3;
        // A^T A (columns of the 3x3 part) and A^T r
        double c[3][3];
        for (int col = 0; col < 3; col++) c[col][0] = A[col], c[col][1] = A[4 + col], c[col][2] = A[8 + col];
        G[0] += c[0][0] * c[0][0] + c[0][1] * c[0][1] + c[0][2] * c[0][2];
        G[1] += c[0][0] * c[1][0] + c[0][1] * c[1][1] + c[0][2] * c[1][2];
        G[2] += c[0][0] * c[2][0] + c[0][1] * c[2][1] + c[0][2] * c[2][2];
        G[3] += c[1][0] * c[1][0] + c[1][1] * c[1][1] + c[1][2] * c[1][2];
        G[4] += c[1][0] * c[2][0] + c[1][1] * c[2][1] + c[1][2] * c[2][2];
        G[5] += c[2][0] * c[2][0] + c[2][1] * c[2][1] + c[2][2] * c[2][2];
        for (int col = 0; col < 3; col++) g[col] += c[col][0] * r[0] + c[col][1] * r[1] + c[col][2] * r[2];
    }
}

bool mocap_body_fit(const MocapBodySource* src, MocapBodyDeformFn deform, void* user, int max_frames, MocapBody* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (cap) err[0] = 0;
    double t0 = tl_time_seconds();
    int n = src->verts;
    out->verts = n, out->faces = src->faces, out->bones = 52, out->topology = src->topology, out->unit = 1.0f;
    memcpy(out->names, src->names, sizeof out->names);
    out->rest = (float*)malloc(sizeof(float) * 3 * (size_t)n);
    out->tri = (uint32_t*)malloc(sizeof(uint32_t) * 3 * (size_t)src->faces);
    out->infl_count = (uint8_t*)calloc((size_t)n, 1);
    out->infl_bone = calloc((size_t)n, sizeof *out->infl_bone);
    out->infl_w = calloc((size_t)n, sizeof *out->infl_w);
    double* AtA = (double*)calloc((size_t)n * 6, sizeof(double));
    double* Atb = (double*)calloc((size_t)n * 3, sizeof(double));
    float* y = (float*)malloc(sizeof(float) * 3 * (size_t)n);
    float(*M)[16] = malloc(sizeof(float) * 16 * 52);
    bool ok = out->rest && out->tri && out->infl_count && out->infl_bone && out->infl_w && AtA && Atb && y && M && n > 0 && src->frames > 0;
    if (!ok) snprintf(err, cap, "%s", TR("Sem memória para o boneco."));
    if (ok) {
        memcpy(out->tri, src->tri, sizeof(uint32_t) * 3 * (size_t)src->faces);
        make_influences(src, out);
        int count = max_frames > 0 && max_frames < src->frames ? max_frames : src->frames, used = 0;
        for (int i = 0; i < count; i++) {
            int f = count > 1 ? (int)lround((double)i * (src->frames - 1) / (count - 1)) : 0;
            if (!deform(user, f, M)) continue;
            mocap_body_reference(src, f, y);
            FitJob j = { out, (const float(*)[16])M, y, AtA, Atb };
            tl_parallel_for((n + BLOCK - 1) / BLOCK, fit_block, &j);
            used++;
        }
        out->fit_frames = used;
        if (!used) {
            snprintf(err, cap, "%s", TR("Nenhum quadro do esqueleto serviu para o boneco."));
            ok = false;
        }
    }
    for (int v = 0; ok && v < n; v++) { // the 3x3 normal equations of each vertex
        const double* G = AtA + (size_t)v * 6;
        const double* g = Atb + (size_t)v * 3;
        double a = G[0], b = G[1], c = G[2], d = G[3], e = G[4], f = G[5];
        double c00 = d * f - e * e, c01 = c * e - b * f, c02 = b * e - c * d, c11 = a * f - c * c, c12 = b * c - a * e, c22 = a * d - b * b;
        double det = a * c00 + b * c01 + c * c02;
        float* x = out->rest + (size_t)v * 3;
        if (fabs(det) < 1e-12) { // cannot happen with rotations; keep the binding's point rather than nonsense
            x[0] = x[1] = x[2] = 0;
            continue;
        }
        x[0] = (float)((c00 * g[0] + c01 * g[1] + c02 * g[2]) / det);
        x[1] = (float)((c01 * g[0] + c11 * g[1] + c12 * g[2]) / det);
        x[2] = (float)((c02 * g[0] + c12 * g[1] + c22 * g[2]) / det);
    }
    free(AtA);
    free(Atb);
    free(y);
    free(M);
    if (!ok) mocap_body_free(out);
    else out->fit_seconds = tl_time_seconds() - t0;
    return ok;
}

void mocap_body_skin(const MocapBody* b, const float (*deform)[16], float* out) {
    for (int v = 0; v < b->verts; v++) {
        double A[12];
        blend(b, v, deform, A);
        const float* x = b->rest + (size_t)v * 3;
        for (int r = 0; r < 3; r++) out[v * 3 + r] = (float)(A[r * 4] * x[0] + A[r * 4 + 1] * x[1] + A[r * 4 + 2] * x[2] + A[r * 4 + 3]);
    }
}

// --- In the scene -----------------------------------------------------------------------------------------------------
static vec3 to_tl(const float* v) { return v3(v[0], -v[2], v[1]); } // RGB MoCap (Y up) -> Tlender (Z up)

static float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

static void set_input(NodeTree* t, int node, const char* name, float a, float b, float c, float d) {
    const NodeDef* def = node_def(t->nodes[node].type);
    for (int i = 0; def && i < def->nin; i++)
        if (!strcmp(def->in[i].name, name)) {
            float* v = t->nodes[node].in[i];
            v[0] = a, v[1] = b, v[2] = c, v[3] = d;
            return;
        }
}

static const char* PROP = "tlender_boneco";

int mocap_body_children(const Scene* s, int armature_object, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->parent != armature_object || o->type != OBJ_MESH) continue;
        if (rig_prop_find(s, i, "", PROP) < 0) continue;
        if (n < cap) out[n] = i;
        n++;
    }
    return n;
}

int mocap_body_to_scene(Scene* s, int armature_object, const MocapBody* b, const float srgb[3], const char* project, const char* kind,
                        char* err, size_t cap) {
    if (cap) err[0] = 0;
    if (armature_object < 0 || armature_object >= s->object_count || s->objects[armature_object].type != OBJ_ARMATURE || !b || !b->verts) {
        snprintf(err, cap, "%s", TR("O boneco precisa da armature do resultado."));
        return -1;
    }
    const Armature* a = object_armature_c(s, &s->objects[armature_object]);
    for (int j = 0; a && j < 52; j++)
        if (armature_find_bone(a, b->names[j]) < 0) a = NULL;
    if (!a) {
        snprintf(err, cap, "%s", TR("O boneco precisa do esqueleto Humanoid52 do RGB MoCap."));
        return -1;
    }
    if (!scene_reserve_objects(s, s->object_count + 1)) {
        snprintf(err, cap, "%s", TR("Sem memória para o boneco."));
        return -1;
    }
    int mi = scene_alloc_mesh(s);
    if (mi < 0) {
        snprintf(err, cap, "%s", TR("Sem memória para o boneco."));
        return -1;
    }
    Mesh* m = &s->meshes[mi];
    m->refcount = 1;
    float unit = b->unit > 0 ? b->unit : 1.0f;
    for (int v = 0; v < b->verts; v++) mesh_add_vert(m, v3_scale(to_tl(b->rest + (size_t)v * 3), unit));
    for (int f = 0; f < b->faces; f++) mesh_add_face(m, b->tri + (size_t)f * 3, 3);
    mesh_rebuild(m);
    int group[52];
    for (int j = 0; j < 52; j++) group[j] = mesh_vgroup_add(m, b->names[j]);
    for (int v = 0; v < b->verts; v++)
        for (int k = 0; k < b->infl_count[v]; k++)
            if (group[b->infl_bone[v][k]] >= 0) mesh_set_weight(m, group[b->infl_bone[v][k]], (uint32_t)v, b->infl_w[v][k]);
    m->vgroup_active = group[0] >= 0 ? group[0] : 0;
    mesh_weights_changed(m);
    mesh_set_smooth(m, true); // RGB MoCap: area-weighted shared vertex normals
    // RGB MoCap's look: a matte surface in its body color (#b5b5b5, or the person's)
    float c[3] = { 181.0f / 255.0f, 181.0f / 255.0f, 181.0f / 255.0f };
    if (srgb) c[0] = srgb[0], c[1] = srgb[1], c[2] = srgb[2];
    float lin[3] = { srgb_to_linear(c[0]), srgb_to_linear(c[1]), srgb_to_linear(c[2]) };
    char name[TL_NAME_LEN];
    snprintf(name, sizeof name, "%.40s", s->objects[armature_object].name);
    for (size_t n = strlen(name); n > 0 && name[n - 1] == ' ';) name[--n] = 0; // "Mocap ExMR " without a video's name
    snprintf(name + strlen(name), sizeof name - strlen(name), " %s", TR("Boneco"));
    int mat = scene_add_material(s, name);
    if (mat >= 0) {
        NodeTree* t = s->materials[mat].tree;
        int pr = t ? nodetree_surface_principled(t) : -1;
        if (pr >= 0) {
            set_input(t, pr, "Base Color", lin[0], lin[1], lin[2], 1);
            set_input(t, pr, "Roughness", 0.85f, 0, 0, 0);
            set_input(t, pr, "Specular IOR Level", 0.25f, 0, 0, 0);
        }
    }
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!o) {
        snprintf(err, cap, "%s", TR("Sem memória para o boneco."));
        return -1;
    }
    int obj = s->object_count - 1;
    o->mesh = mi;
    o->parent = armature_object;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = armature_object;
    o->color[0] = c[0], o->color[1] = c[1], o->color[2] = c[2];
    if (mat >= 0) object_set_material(o, mat);
    char tag[1200];
    snprintf(tag, sizeof tag, "%s|%s", project ? project : "", kind ? kind : "");
    int p = rig_prop_add(s, obj, "", PROP, PROP_STRING);
    if (p >= 0) rig_prop_set_text(s, p, tag);
    Armature* am = object_armature(s, &s->objects[armature_object]);
    if (am) am->in_front = true; // the bones over the body, as RGB MoCap draws them
    scene_update_world(s);
    return obj;
}

// --- The whole thing, with a cache ------------------------------------------------------------------------------------
#define CACHE_SLOTS 8
static struct {
    char key[1200];
    int64_t size, mtime;
    MocapBody body;
    unsigned used;
} g_cache[CACHE_SLOTS];
static unsigned g_clock;

void mocap_body_cache_clear(void) {
    for (int i = 0; i < CACHE_SLOTS; i++) mocap_body_free(&g_cache[i].body), g_cache[i].key[0] = 0;
}

static const MocapBody* cached(const char* key, int64_t size, int64_t mtime) {
    for (int i = 0; i < CACHE_SLOTS; i++)
        if (g_cache[i].key[0] && !strcmp(g_cache[i].key, key) && g_cache[i].size == size && g_cache[i].mtime == mtime) {
            g_cache[i].used = ++g_clock;
            return &g_cache[i].body;
        }
    return NULL;
}

static const MocapBody* remember(const char* key, int64_t size, int64_t mtime, MocapBody* b) {
    int slot = 0;
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (!g_cache[i].key[0]) {
            slot = i;
            break;
        }
        if (g_cache[i].used < g_cache[slot].used) slot = i;
    }
    mocap_body_free(&g_cache[slot].body);
    snprintf(g_cache[slot].key, sizeof g_cache[slot].key, "%s", key);
    g_cache[slot].size = size, g_cache[slot].mtime = mtime;
    g_cache[slot].body = *b;
    g_cache[slot].used = ++g_clock;
    memset(b, 0, sizeof *b);
    return &g_cache[slot].body;
}

#define FIT_FRAMES 120

int mocap_body_attach(Scene* s, int armature_object, const char* project, const char* kind, const float srgb[3], char* err, size_t cap) {
    if (cap) err[0] = 0;
    char key[1200], path[2048];
    snprintf(key, sizeof key, "%s|%s", project, kind);
    snprintf(path, sizeof path, "%s/%s_mixamo.json", project, kind);
    int64_t size = 0, mtime = 0;
    if (!tl_file_info(path, &size, &mtime)) {
        snprintf(err, cap, TR("O resultado %s ainda não foi preparado (falta %s)."), kind, path);
        return -1;
    }
    const MocapBody* b = cached(key, size, mtime);
    if (!b) {
        MocapRigMotion m; // the motion as RGB MoCap made it (the scene's may be moved by "Ajustar à imagem")
        if (!mocap_rig_motion_load(project, kind, &m, err, cap)) return -1;
        MocapBodySource src;
        bool ok = mocap_body_source_load(project, kind, &m, &src, err, cap);
        MocapBody fit;
        if (ok) ok = mocap_body_fit(&src, mocap_body_rig_deform, &m, FIT_FRAMES, &fit, err, cap);
        mocap_body_source_free(&src);
        mocap_rig_motion_free(&m);
        if (!ok) return -1;
        b = remember(key, size, mtime, &fit);
    }
    return mocap_body_to_scene(s, armature_object, b, srgb, project, kind, err, cap);
}

// --- An RGB MoCap FBX imported into the scene -------------------------------------------------------------------------
// Its armature (RG6: Z up in armature space, the units on the object, frame 1 the reference pose when there is one) has
// the same motion as the result it was exported from, up to a rigid move per frame ("na origem") and the unit; its rest
// is the export's (T or A pose). The source is found by that motion, and the boneco fitted to this armature's own
// deformation with the per-frame move taken out (mb_procrustes).
typedef struct ImportedRig {
    Scene* s;
    int arm;
    int first;               // the scene frame of the motion's first frame
    int frames;
    int map[52];             // the rig's bone -> the armature's
    float unit;              // the armature's units per metre
    const MocapRigMotion* m; // the source's motion (its joints: where the move is measured)
} ImportedRig;

static int find_bone(const Armature* a, const char* name) {
    int b = armature_find_bone(a, name);
    if (b >= 0) return b;
    for (int i = 0; i < a->bone_count; i++) { // "prefix:Name"
        const char* c = strrchr(a->bones[i].name, ':');
        if (c && !strcmp(c + 1, name)) return i;
    }
    return -1;
}

static vec3 tl_to_rgb(vec3 v) { return v3(v.x, v.z, -v.y); }

// The armature's posed heads at a frame of the motion (RGB MoCap axes, its units)
static bool imported_heads(ImportedRig* r, int frame, float* out) {
    anim_evaluate_scene(r->s, (float)(r->first + frame));
    scene_update_world(r->s);
    const Armature* a = object_armature_c(r->s, &r->s->objects[r->arm]);
    if (!a) return false;
    for (int j = 0; j < 52; j++) {
        const mat4* p = &a->bones[r->map[j]].pose;
        vec3 h = tl_to_rgb(v3(p->m[12], p->m[13], p->m[14]));
        out[j * 3] = h.x, out[j * 3 + 1] = h.y, out[j * 3 + 2] = h.z;
    }
    return true;
}

static void motion_heads(const MocapRigMotion* m, int frame, float* out) {
    for (int j = 0; j < 52; j++) {
        const float* W = m->world + ((size_t)frame * (size_t)m->bones + (size_t)j) * 16;
        out[j * 3] = W[3], out[j * 3 + 1] = W[7], out[j * 3 + 2] = W[11];
    }
}

static bool imported_deform(void* user, int frame, float (*out)[16]) {
    ImportedRig* r = (ImportedRig*)user;
    if (frame < 0 || frame >= r->frames) return false;
    float q[156], p[156], R[9], sc, t[3];
    if (!imported_heads(r, frame, q)) return false;
    motion_heads(r->m, frame, p);
    for (int i = 0; i < 156; i++) q[i] /= r->unit;
    mb_procrustes(p, q, 52, R, &sc, t); // q ~ s R p + t: the move of this frame (s ~ 1 now)
    const Armature* a = object_armature_c(r->s, &r->s->objects[r->arm]);
    for (int j = 0; j < 52; j++) {
        mat4 d = bone_deform_matrix(&a->bones[r->map[j]]); // column major, Tlender axes, the armature's units
        // RGB MoCap axes (rgb = (x, z, -y) of Tlender's), metres, then the frame's move taken out: R^T (M - t)
        static const int ax[3] = { 0, 2, 1 };
        static const float sg[3] = { 1, 1, -1 };
        double Mr[9], mt[3];
        for (int rr = 0; rr < 3; rr++) {
            for (int cc = 0; cc < 3; cc++) Mr[rr * 3 + cc] = sg[rr] * sg[cc] * d.m[ax[cc] * 4 + ax[rr]];
            mt[rr] = sg[rr] * d.m[12 + ax[rr]] / r->unit - t[rr];
        }
        float* o = out[j];
        for (int rr = 0; rr < 3; rr++) {
            for (int cc = 0; cc < 3; cc++) o[rr * 4 + cc] = (float)(R[rr] * Mr[cc] + R[3 + rr] * Mr[3 + cc] + R[6 + rr] * Mr[6 + cc]);
            o[rr * 4 + 3] = (float)(R[rr] * mt[0] + R[3 + rr] * mt[1] + R[6 + rr] * mt[2]);
        }
        o[12] = o[13] = o[14] = 0, o[15] = 1;
    }
    return true;
}

typedef struct FindResults {
    char (*paths)[1024];
    int n, cap;
} FindResults;

typedef struct WalkCtx {
    const char* dir;
    int depth;
    FindResults* fr;
} WalkCtx;

static void walk(const char* dir, int depth, FindResults* fr);

static void walk_entry(void* user, const TlDirEntry* e) {
    WalkCtx* w = (WalkCtx*)user;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", w->dir, e->name);
    if (e->is_dir) {
        if (w->depth < 10 && e->name[0] != '.') walk(path, w->depth + 1, w->fr);
        return;
    }
    size_t n = strlen(e->name), k = strlen("_mixamo.json");
    if (n > k && !strcmp(e->name + n - k, "_mixamo.json") && w->fr->n < w->fr->cap) snprintf(w->fr->paths[w->fr->n++], 1024, "%s", path);
}

static void walk(const char* dir, int depth, FindResults* fr) {
    WalkCtx w = { dir, depth, fr };
    tl_dir_walk(dir, walk_entry, &w);
}

#define MAX_CANDIDATES 256
#define MATCH_FRAMES 8

static const char* const HUMANOID52[52] = {
    "Hips", "LeftUpLeg", "RightUpLeg", "Spine", "LeftLeg", "RightLeg", "Spine1", "LeftFoot", "RightFoot", "Spine2", "LeftToeBase",
    "RightToeBase", "Neck", "LeftShoulder", "RightShoulder", "Head", "LeftArm", "RightArm", "LeftForeArm", "RightForeArm", "LeftHand",
    "RightHand", "LeftHandThumb1", "LeftHandThumb2", "LeftHandThumb3", "LeftHandIndex1", "LeftHandIndex2", "LeftHandIndex3",
    "LeftHandMiddle1", "LeftHandMiddle2", "LeftHandMiddle3", "LeftHandRing1", "LeftHandRing2", "LeftHandRing3", "LeftHandPinky1",
    "LeftHandPinky2", "LeftHandPinky3", "RightHandThumb1", "RightHandThumb2", "RightHandThumb3", "RightHandIndex1", "RightHandIndex2",
    "RightHandIndex3", "RightHandMiddle1", "RightHandMiddle2", "RightHandMiddle3", "RightHandRing1", "RightHandRing2", "RightHandRing3",
    "RightHandPinky1", "RightHandPinky2", "RightHandPinky3"
};

int mocap_body_attach_imported(Scene* s, int armature, const char* home, char* project, size_t pcap, char* kind, size_t kcap, char* err, size_t cap) {
    if (cap) err[0] = 0;
    if (pcap) project[0] = 0;
    if (kcap) kind[0] = 0;
    if (armature < 0 || armature >= s->object_count || s->objects[armature].type != OBJ_ARMATURE) {
        snprintf(err, cap, "%s", TR("Selecione a armature do FBX do RGB MoCap."));
        return -1;
    }
    const Object* ao = &s->objects[armature];
    const Armature* a = object_armature_c(s, ao);
    int act = ao->layer_action[0];
    float k0 = 0, k1 = -1;
    if (!a || act < 0 || act >= s->action_cap || !action_key_range(&s->actions[act], &k0, &k1)) {
        snprintf(err, cap, "%s", TR("A armature não tem movimento."));
        return -1;
    }
    int pr = rig_prop_find(s, armature, "", "rgbmocap_reference_frame");
    int first = (int)lroundf(k0) + (pr >= 0 && s->rig.props[pr].value >= 0.5f ? 1 : 0); // the reference pose comes first
    int frames = (int)lroundf(k1) - first + 1;
    ImportedRig r = { s, armature, first, frames, { 0 }, 1.0f, NULL };
    for (int j = 0; j < 52; j++)
        if ((r.map[j] = find_bone(a, HUMANOID52[j])) < 0) {
            snprintf(err, cap, TR("A armature não tem o osso %s do Humanoid52."), HUMANOID52[j]);
            return -1;
        }
    if (frames < 2) {
        snprintf(err, cap, "%s", TR("A armature não tem movimento."));
        return -1;
    }
    // the armature's joints at a few frames (evaluating the scene: put back at the end)
    float cur = (float)s->frame_current;
    static float q[MATCH_FRAMES][156];
    int fk[MATCH_FRAMES], K = frames < MATCH_FRAMES ? frames : MATCH_FRAMES;
    for (int k = 0; k < K; k++) {
        fk[k] = K > 1 ? (int)lround((double)k * (frames - 1) / (K - 1)) : 0;
        imported_heads(&r, fk[k], q[k]);
    }
    // every result under <home>/projects: the one whose motion this is
    FindResults fr = { calloc(MAX_CANDIDATES, 1024), 0, MAX_CANDIDATES };
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/projects", home && home[0] ? home : ".");
    if (fr.paths) walk(dir, 0, &fr);
    double best = 1e30, best_unit = 1;
    char best_dir[1024] = "", best_kind[64] = "";
    for (int c = 0; c < fr.n; c++) {
        char d[1024], kd[256];
        snprintf(d, sizeof d, "%s", fr.paths[c]);
        char* slash = strrchr(d, '/');
        if (!slash) continue;
        *slash = 0;
        snprintf(kd, sizeof kd, "%s", slash + 1);
        kd[strlen(kd) - strlen("_mixamo.json")] = 0;
        if (strlen(kd) >= sizeof best_kind) continue;
        static MocapRigMotion m;
        char e2[256];
        if (!mocap_rig_motion_load(d, kd, &m, e2, sizeof e2)) continue;
        if (m.bones == 52 && m.frames == frames) {
            double score = 0, unit = 0;
            for (int k = 0; k < K; k++) {
                float p[156], R[9], sc, t[3];
                motion_heads(&m, fk[k], p);
                mb_procrustes(p, q[k], 52, R, &sc, t);
                double e = 0;
                for (int j = 0; j < 52; j++) {
                    double x[3];
                    for (int rr = 0; rr < 3; rr++)
                        x[rr] = sc * (R[rr * 3] * p[j * 3] + R[rr * 3 + 1] * p[j * 3 + 1] + R[rr * 3 + 2] * p[j * 3 + 2]) + t[rr];
                    double dx = x[0] - q[k][j * 3], dy = x[1] - q[k][j * 3 + 1], dz = x[2] - q[k][j * 3 + 2];
                    e += (dx * dx + dy * dy + dz * dz) / ((double)sc * sc);
                }
                score += e / 52.0;
                unit += sc;
            }
            score = sqrt(score / K);
            if (score < best) {
                best = score, best_unit = unit / K;
                snprintf(best_dir, sizeof best_dir, "%s", d);
                snprintf(best_kind, sizeof best_kind, "%s", kd);
            }
        }
        mocap_rig_motion_free(&m);
    }
    free(fr.paths);
    anim_evaluate_scene(s, cur);
    scene_update_world(s);
    if (!best_dir[0] || best > 0.005) {
        if (best_dir[0]) snprintf(err, cap, TR("Nenhum resultado em %s tem este movimento (o mais perto difere %.0f mm)."), dir, best * 1000.0);
        else snprintf(err, cap, TR("Nenhum resultado de %d quadros em %s (o projeto de origem do FBX)."), frames, dir);
        return -1;
    }
    snprintf(project, pcap, "%s", best_dir);
    snprintf(kind, kcap, "%s", best_kind);
    static MocapRigMotion m;
    if (!mocap_rig_motion_load(best_dir, best_kind, &m, err, cap)) return -1;
    r.unit = (float)best_unit;
    r.m = &m;
    static MocapBodySource src;
    bool ok = mocap_body_source_load(best_dir, best_kind, &m, &src, err, cap);
    MocapBody b;
    if (ok) ok = mocap_body_fit(&src, imported_deform, &r, FIT_FRAMES, &b, err, cap);
    mocap_body_source_free(&src);
    mocap_rig_motion_free(&m);
    anim_evaluate_scene(s, cur);
    scene_update_world(s);
    if (!ok) return -1;
    b.unit = r.unit;
    int obj = mocap_body_to_scene(s, armature, &b, NULL, best_dir, best_kind, err, cap);
    mocap_body_free(&b);
    return obj;
}
