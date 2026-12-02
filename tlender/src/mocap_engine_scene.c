// The mocap engine's result in the scene (mocap_engine_scene.h, plan RG5).
#include "mocap_engine_scene.h"
#include "action.h"
#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "io_json.h"
#include "io_npy.h"
#include "math3d.h"
#include "crashlog.h"
#include "platform.h"
#include "scene.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mocap_rig_motion_free(MocapRigMotion* m) {
    if (!m) return;
    free(m->world);
    memset(m, 0, sizeof *m);
}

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

// A file name the json gives: a plain name inside the project (no folders), as RGB MoCap checks too
static bool plain_name(const char* s) { return s && s[0] && !strchr(s, '/') && !strchr(s, '\\') && strcmp(s, "..") && strcmp(s, "."); }

static bool shape_is(const TlNpy* a, int ndim, long long d0, long long d1, long long d2) {
    if (!a || a->ndim != ndim) return false;
    long long d[3] = { d0, d1, d2 };
    for (int i = 0; i < ndim && i < 3; i++)
        if (d[i] >= 0 && a->shape[i] != d[i]) return false;
    return true;
}

static int g_last_despiked;
int mocap_rig_motion_last_despiked(void) { return g_last_despiked; }

bool mocap_rig_motion_load(const char* project, const char* kind, MocapRigMotion* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (cap) err[0] = 0;
    char path[2048];
    snprintf(path, sizeof path, "%s/%s_mixamo.json", project, kind);
    size_t len = 0;
    char* text = read_text(path, &len);
    if (!text) {
        snprintf(err, cap, TR("O resultado %s ainda não foi preparado (falta %s)."), kind, path);
        return false;
    }
    JsonDoc d;
    char jerr[256];
    bool ok = json_parse(text, len, &d, jerr, sizeof jerr);
    free(text);
    if (!ok) {
        snprintf(err, cap, "%s: %s", path, jerr);
        return false;
    }
    const JsonValue* r = &d.root;
    const JsonValue* names = json_get(r, "names");
    const char* frames_file = json_get_str(r, "frames_file", "");
    const char* asset_file = json_get_str(r, "asset_file", "");
    out->fps = (float)json_get_num(r, "fps", 30.0);
    out->bones = (int)json_len(names);
    snprintf(out->kind, sizeof out->kind, "%s", kind);
    snprintf(out->model, sizeof out->model, "%s", json_get_str(r, "source_model", ""));
    char fpath[2048], apath[2048];
    ok = out->bones > 0 && out->bones <= MOCAP_RIG_MAX_BONES && plain_name(frames_file) && plain_name(asset_file) && out->fps > 0;
    if (!ok) snprintf(err, cap, TR("%s não é um resultado preparado do RGB MoCap."), path);
    for (int j = 0; ok && j < out->bones; j++) snprintf(out->names[j], sizeof out->names[j], "%s", json_str(json_at(names, (size_t)j), "?"));
    snprintf(fpath, sizeof fpath, "%s/%s", project, frames_file);
    snprintf(apath, sizeof apath, "%s/%s", project, asset_file);
    json_free(&d);
    if (!ok) return false;
    TlNpz z;
    if (!npz_read_file(apath, &z, err, cap)) return false;
    const TlNpy* parents = npz_get(&z, "parents");
    const TlNpy* rest = npz_get(&z, "fbx_rest");
    const TlNpy* rf = npz_get(&z, "fbx_rest_frames");
    const TlNpy* disp = npz_get(&z, "fbx_display_frames");
    const TlNpy* tip = npz_get(&z, "fbx_tip_local");
    int n = out->bones;
    ok = shape_is(parents, 1, n, -1, -1) && shape_is(rest, 2, n, 3, -1) && shape_is(rf, 3, n, 3, 3) && shape_is(disp, 3, n, 3, 3) &&
         shape_is(tip, 2, n, 3, -1);
    if (!ok) snprintf(err, cap, TR("%s não tem o repouso do FBX (prepare a prévia de novo)."), apath);
    for (int j = 0; ok && j < n; j++) {
        out->parents[j] = (int)parents->data[j];
        if (j == 0 ? out->parents[j] != -1 : (out->parents[j] < 0 || out->parents[j] >= j)) {
            snprintf(err, cap, TR("%s: hierarquia inválida."), apath);
            ok = false;
        }
        for (int k = 0; k < 3; k++) out->rest[j][k] = rest->data[j * 3 + k], out->tip[j][k] = tip->data[j * 3 + k];
        for (int k = 0; k < 9; k++) out->rest_frames[j][k] = rf->data[j * 9 + k], out->display[j][k] = disp->data[j * 9 + k];
    }
    npz_free(&z);
    if (!ok) return false;
    TlNpy fr;
    if (!npy_read_file(fpath, &fr, err, cap)) return false;
    if (!(fr.ndim == 4 && fr.shape[1] == n && fr.shape[2] == 4 && fr.shape[3] == 4 && fr.shape[0] > 0)) {
        snprintf(err, cap, TR("%s não tem a forma (quadros, %d, 4, 4)."), fpath, n);
        npy_free(&fr);
        return false;
    }
    out->frames = (int)fr.shape[0];
    out->world = fr.data; // owned now
    int fixed = mocap_rig_motion_despike(out);
    g_last_despiked = fixed;
    if (fixed) tl_log(TL_LOG_INFO, "mocap: %d quadro(s) com tranco da pelve corrigidos em %s", fixed, kind);
    return true;
}

// --- The flicks of the root (mocap_rig_motion_despike) ---
static void rm_quat(const float* M, float q[4]) { // the rotation of a row major 4x4
    mat4 c = mat4_identity();
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) c.m[k * 4 + r] = M[r * 4 + k];
    quat_from_mat4(c, q);
}

static float rm_median(float* v, int n) { // sorts v
    for (int i = 1; i < n; i++) {
        float x = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > x) v[j + 1] = v[j], j--;
        v[j + 1] = x;
    }
    return v[n / 2];
}

int mocap_rig_motion_despike(MocapRigMotion* m) {
    int n = m ? m->frames : 0, nb = m ? m->bones : 0;
    if (n < 9 || nb < 1 || !m->world) return 0;
    float (*q)[4] = malloc(sizeof *q * (size_t)n);
    vec3* p = malloc(sizeof *p * (size_t)n);
    float* dp = malloc(sizeof *dp * (size_t)n);
    float* dr = malloc(sizeof *dr * (size_t)n);
    float* tmp = malloc(sizeof *tmp * (size_t)(n > 16 ? n : 16));
    unsigned char* bad = calloc((size_t)n, 1);
    int fixed = 0;
    if (!q || !p || !dp || !dr || !tmp || !bad) goto done;
    for (int f = 0; f < n; f++) {
        const float* M = m->world + (size_t)f * (size_t)nb * 16; // bone 0: the root
        rm_quat(M, q[f]);
        if (f && q[f][0] * q[f - 1][0] + q[f][1] * q[f - 1][1] + q[f][2] * q[f - 1][2] + q[f][3] * q[f - 1][3] < 0.0f)
            for (int k = 0; k < 4; k++) q[f][k] = -q[f][k]; // the same hemisphere as the frame before
        p[f] = v3(M[3], M[7], M[11]);
    }
    // each frame against the median of the 7 around it (each component; the turn's renormalized)
    for (int f = 0; f < n; f++) {
        int a = f - 3 < 0 ? 0 : f - 3, b = f + 3 >= n ? n - 1 : f + 3, w = b - a + 1;
        float med[7];
        for (int c = 0; c < 7; c++) {
            for (int k = 0; k < w; k++) tmp[k] = c < 3 ? v3_get(p[a + k], c) : q[a + k][c - 3];
            med[c] = rm_median(tmp, w);
        }
        dp[f] = v3_len(v3_sub(p[f], v3(med[0], med[1], med[2])));
        float mq[4] = { med[3], med[4], med[5], med[6] };
        quat_normalize(mq);
        float d = fabsf(mq[0] * q[f][0] + mq[1] * q[f][1] + mq[2] * q[f][2] + mq[3] * q[f][3]);
        dr[f] = 2.0f * acosf(d > 1.0f ? 1.0f : d);
    }
    // the take's usual distance from the median (a robust scale), and the limits: 6 times it, at least 2 cm / 5 degrees
    memcpy(tmp, dp, sizeof *tmp * (size_t)n);
    float sp = rm_median(tmp, n);
    memcpy(tmp, dr, sizeof *tmp * (size_t)n);
    float sr = rm_median(tmp, n);
    float lp = fmaxf(0.02f, 6.0f * sp), lr = fmaxf(TL_DEG2RAD(5.0f), 6.0f * sr);
    for (int f = 0; f < n; f++) bad[f] = dp[f] > lp || dr[f] > lr;
    for (int f = 1; f < n - 1; f++) {
        if (!bad[f]) continue;
        int e = f;
        while (e < n && bad[e]) e++;
        // a run of up to 3 frames between good frames: the root interpolated from the frame before to the frame after
        if (e - f <= 3 && e < n && f > 0) {
            int g0 = f - 1, g1 = e;
            for (int k = f; k < e; k++) {
                float t = (float)(k - g0) / (float)(g1 - g0), nq[4];
                quat_slerp(q[g0], q[g1], t, nq);
                vec3 np = v3_add(p[g0], v3_scale(v3_sub(p[g1], p[g0]), t));
                // delta = new root * old root^-1 (row major), applied to every bone of the frame: the pose stays
                mat4 R0 = mat4_from_quat(q[k]), R1 = mat4_from_quat(nq); // column major rotations
                float D[9];
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 3; c++) {
                        float s = 0.0f;
                        for (int j = 0; j < 3; j++) s += R1.m[j * 4 + r] * R0.m[j * 4 + c]; // R1 * R0^T
                        D[r * 3 + c] = s;
                    }
                vec3 t0 = v3(D[0] * p[k].x + D[1] * p[k].y + D[2] * p[k].z, D[3] * p[k].x + D[4] * p[k].y + D[5] * p[k].z,
                             D[6] * p[k].x + D[7] * p[k].y + D[8] * p[k].z);
                vec3 tr = v3_sub(np, t0);
                for (int bn = 0; bn < nb; bn++) {
                    float* M = m->world + ((size_t)k * (size_t)nb + (size_t)bn) * 16, O[16];
                    memcpy(O, M, sizeof O);
                    for (int r = 0; r < 3; r++) {
                        for (int c = 0; c < 4; c++) M[r * 4 + c] = D[r * 3] * O[c] + D[r * 3 + 1] * O[4 + c] + D[r * 3 + 2] * O[8 + c];
                        M[r * 4 + 3] += v3_get(tr, r);
                    }
                }
                fixed++;
            }
        }
        f = e;
    }
done:
    free(q), free(p), free(dp), free(dr), free(tmp), free(bad);
    return fixed;
}

// RGB MoCap's axes (Y up, Z front) -> Tlender's (Z up, -Y front): (x, y, z) -> (x, -z, y)
static void to_tl(const float v[3], float o[3]) { o[0] = v[0], o[1] = -v[2], o[2] = v[1]; }

static void m3_mul(const float a[9], const float b[9], float o[9]) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) o[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
}

// Rotation (row major) + position (RGB MoCap axes) -> a column major mat4 in Tlender's axes
static void frame_to_tl(const float R[9], const float p[3], float out[16]) {
    memset(out, 0, sizeof(float) * 16);
    for (int c = 0; c < 3; c++) {
        float col[3] = { R[c], R[3 + c], R[6 + c] }, t[3];
        to_tl(col, t);
        out[c * 4] = t[0], out[c * 4 + 1] = t[1], out[c * 4 + 2] = t[2];
    }
    float t[3];
    to_tl(p, t);
    out[12] = t[0], out[13] = t[1], out[14] = t[2], out[15] = 1.0f;
}

void mocap_rig_motion_bone_world(const MocapRigMotion* m, int frame, int bone, float out[16]) {
    const float* M = m->world + ((size_t)frame * (size_t)m->bones + (size_t)bone) * 16;
    float R[9] = { M[0], M[1], M[2], M[4], M[5], M[6], M[8], M[9], M[10] }, W[9];
    float p[3] = { M[3], M[7], M[11] };
    m3_mul(R, m->display[bone], W);
    frame_to_tl(W, p, out);
}

static vec3 v3f(const float v[3]) { return v3(v[0], v[1], v[2]); }

static int g_root_mode = MOCAP_ROOT_ON;
void mocap_rig_set_root_mode(int mode) { g_root_mode = mode == MOCAP_ROOT_IN_PLACE ? MOCAP_ROOT_IN_PLACE : MOCAP_ROOT_ON; }
int mocap_rig_root_mode(void) { return g_root_mode; }

void mocap_rig_motion_travel(const MocapRigMotion* m, int mode, float (*off)[2]) {
    int n = m->frames;
    if (mode == MOCAP_ROOT_DEFAULT) mode = g_root_mode;
    if (mode != MOCAP_ROOT_IN_PLACE || n <= 0) {
        for (int f = 0; f < n; f++) off[f][0] = off[f][1] = 0;
        return;
    }
    // the hips over the floor at each frame, then their 1 s moving average (the travel; the sway around it stays)
    float(*hip)[2] = malloc(sizeof *hip * (size_t)n);
    if (!hip) {
        for (int f = 0; f < n; f++) off[f][0] = off[f][1] = 0;
        return;
    }
    for (int f = 0; f < n; f++) {
        float w[16];
        mocap_rig_motion_bone_world(m, f, 0, w);
        hip[f][0] = w[12], hip[f][1] = w[13];
    }
    int half = (int)lroundf((m->fps > 0 ? m->fps : 30.0f) * 0.5f);
    for (int f = 0; f < n; f++) {
        int a = f - half < 0 ? 0 : f - half, b = f + half >= n ? n - 1 : f + half;
        double sx = 0, sy = 0;
        for (int k = a; k <= b; k++) sx += hip[k][0], sy += hip[k][1];
        off[f][0] = (float)(sx / (b - a + 1)), off[f][1] = (float)(sy / (b - a + 1));
    }
    free(hip);
}

int mocap_rig_motion_to_scene(Scene* s, const MocapRigMotion* m, const MocapRigSceneOptions* opt, char* err, size_t cap) {
    if (cap) err[0] = 0;
    if (!s || !m || m->bones <= 0 || !m->world) {
        snprintf(err, cap, "%s", TR("Sem movimento para aplicar."));
        return -1;
    }
    int object = scene_add_armature(s, v3(0, 0, 0));
    if (object < 0) {
        snprintf(err, cap, "%s", TR("Não deu para criar a armature."));
        return -1;
    }
    scene_rename_object(s, object, opt && opt->name && opt->name[0] ? opt->name : "Mocap");
    Armature* a = object_armature(s, &s->objects[object]);
    a->bone_count = 0; // the bone a new armature comes with
    a->revision++;
    int n = m->bones;
    for (int j = 0; j < n; j++) {
        float h[3], axes[16];
        to_tl(m->rest[j], h);
        frame_to_tl(m->rest_frames[j], m->rest[j], axes);
        // length: to the middle of the children, a leaf to its end marker
        float len = 0, sum[3] = { 0, 0, 0 };
        int kids = 0;
        for (int c = j + 1; c < n; c++)
            if (m->parents[c] == j) {
                for (int k = 0; k < 3; k++) sum[k] += m->rest[c][k];
                kids++;
            }
        if (kids) {
            float d[3];
            for (int k = 0; k < 3; k++) d[k] = sum[k] / (float)kids - m->rest[j][k];
            len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        } else len = sqrtf(m->tip[j][0] * m->tip[j][0] + m->tip[j][1] * m->tip[j][1] + m->tip[j][2] * m->tip[j][2]);
        if (len < 0.01f) len = 0.01f;
        vec3 head = v3f(h), y = v3(axes[4], axes[5], axes[6]), z = v3(axes[8], axes[9], axes[10]);
        vec3 tail = v3_add(head, v3_scale(y, len));
        int b = armature_add_bone(a, m->names[j], head, tail);
        if (b < 0) {
            snprintf(err, cap, "%s", TR("Não deu para criar a armature."));
            return -1;
        }
        a->bones[b].roll = bone_roll_from_z(head, tail, z);
        if (m->parents[j] >= 0) armature_set_bone_parent(a, b, m->parents[j], false);
    }
    a->active = 0;
    armature_update(a);
    int start = opt && opt->frame_start ? opt->frame_start : 1;
    float(*travel)[2] = malloc(sizeof *travel * (size_t)m->frames);
    if (!travel) {
        snprintf(err, cap, "%s", TR("Sem memória."));
        return -1;
    }
    mocap_rig_motion_travel(m, opt ? opt->root_mode : MOCAP_ROOT_DEFAULT, travel);
    for (int f = 0; f < m->frames; f++) {
        for (int j = 0; j < n; j++) { // parents first: the file's order
            mat4 pose;
            mocap_rig_motion_bone_world(m, f, j, pose.m);
            pose.m[12] -= travel[f][0], pose.m[13] -= travel[f][1]; // in place: the travel on the floor out
            Bone* b = &a->bones[j];
            vec3 old_scale = b->scale;
            armature_set_pose_matrix(a, j, pose);
            b->scale = old_scale;
            if (j > 0) b->loc = v3(0, 0, 0); // the bones are rigid: only the root moves
            b->pose = pose;
            anim_key_bone(s, object, j, (float)(start + f), KEY_ROT | (j == 0 ? KEY_LOC : 0), 0, 0);
        }
    }
    free(travel);
    if (opt && opt->set_fps) s->fps = m->fps;
    if (opt && opt->set_range) s->frame_start = start, s->frame_end = start + m->frames - 1, s->frame_current = start;
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return object;
}
