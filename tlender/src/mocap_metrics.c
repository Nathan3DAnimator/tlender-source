// The mocap test bench's truth files and metrics (MC4, mocap_bench.h). Pure: no scene, no renderer.
#include "mocap_bench.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "math3d.h"
#include "platform.h"

// --- The joints -----------------------------------------------------------------------------------------------------
static const struct { const char* name; int parent; } k_joints[MBJ_COUNT] = {
    { "Hips", -1 },           { "Spine", MBJ_HIPS },        { "Chest", MBJ_SPINE },         { "UpperChest", MBJ_CHEST },
    { "Neck", MBJ_UPPER_CHEST }, { "Head", MBJ_NECK },      { "HeadTop", MBJ_HEAD },
    { "LeftShoulder", MBJ_UPPER_CHEST }, { "LeftUpperArm", MBJ_L_SHOULDER }, { "LeftLowerArm", MBJ_L_UPPER_ARM },
    { "LeftHand", MBJ_L_LOWER_ARM }, { "LeftHandTip", MBJ_L_HAND },
    { "RightShoulder", MBJ_UPPER_CHEST }, { "RightUpperArm", MBJ_R_SHOULDER }, { "RightLowerArm", MBJ_R_UPPER_ARM },
    { "RightHand", MBJ_R_LOWER_ARM }, { "RightHandTip", MBJ_R_HAND },
    { "LeftUpperLeg", MBJ_HIPS }, { "LeftLowerLeg", MBJ_L_UPPER_LEG }, { "LeftFoot", MBJ_L_LOWER_LEG },
    { "LeftToes", MBJ_L_FOOT }, { "LeftToeTip", MBJ_L_TOES },
    { "RightUpperLeg", MBJ_HIPS }, { "RightLowerLeg", MBJ_R_UPPER_LEG }, { "RightFoot", MBJ_R_LOWER_LEG },
    { "RightToes", MBJ_R_FOOT }, { "RightToeTip", MBJ_R_TOES },
};

const char* mb_joint_name(int j) { return j >= 0 && j < MBJ_COUNT ? k_joints[j].name : ""; }
int mb_joint_parent(int j) { return j >= 0 && j < MBJ_COUNT ? k_joints[j].parent : -1; }
int mb_joint_find(const char* name) {
    for (int j = 0; name && j < MBJ_COUNT; j++)
        if (strcmp(k_joints[j].name, name) == 0) return j;
    return -1;
}

// --- The take -------------------------------------------------------------------------------------------------------
void mb_take_free(MbTake* k) {
    if (!k) return;
    free(k->t);
    free(k->joints);
    free(k->contact);
    free(k->face_t);
    free(k->face);
    free(k->fbone_t);
    free(k->fbone);
    for (int i = 0; i < MB_MAX_SOURCES; i++) free(k->src[i].cam), free(k->src[i].uv);
    memset(k, 0, sizeof *k);
}

static const char* mb_or_dash(const char* s) { return s && s[0] ? s : "-"; }

bool mb_take_write(const MbTake* k, const char* dir, const char* file, char* err, size_t err_cap) {
    char path[MB_PATH_LEN * 2];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return snprintf(err, err_cap, "não abriu %s para gravar", path), false;
    fprintf(f, "tlmocap_verdade 1\n");
    fprintf(f, "# Banco de mocap do Tlender (MC4): metros, mundo com Z para cima, tempo do take em segundos.\n");
    fprintf(f, "# tempo do take = offset + escala * tempo da fonte; quadro k da fonte em k / fps.\n");
    fprintf(f, "cena %s\nduracao %.6f\nchao %.6f\n", mb_or_dash(k->scene), k->duration, (double)k->ground_z);
    if (k->joint_count > 0 && k->frames > 0) {
        fprintf(f, "juntas %d", k->joint_count);
        for (int j = 0; j < k->joint_count; j++) fprintf(f, " %s", k->joint_id[j] >= 0 ? mb_joint_name(k->joint_id[j]) : "?");
        fprintf(f, "\nquadros %d contatos %d\n", k->frames, k->contact ? 1 : 0);
        for (int i = 0; i < k->frames; i++) {
            fprintf(f, "q %.6f", k->t[i]);
            const float* p = &k->joints[(size_t)i * k->joint_count * 3];
            for (int c = 0; c < k->joint_count * 3; c++) fprintf(f, " %.5f", (double)p[c]);
            if (k->contact) fprintf(f, " %d %d", k->contact[i * 2], k->contact[i * 2 + 1]);
            fputc('\n', f);
        }
    }
    if (k->face_frames > 0) {
        fprintf(f, "rosto %d\n", k->face_frames);
        for (int i = 0; i < k->face_frames; i++) {
            fprintf(f, "r %.6f", k->face_t[i]);
            for (int c = 0; c < MB_FACE_COUNT; c++) fprintf(f, " %.4f", (double)k->face[(size_t)i * MB_FACE_COUNT + c]);
            fputc('\n', f);
        }
    }
    if (k->fbone_count > 0 && k->fbone_frames > 0) {
        fprintf(f, "# ossos do rosto: por osso x y z (m, mundo) e w x y z (rotação da pose no mundo, com a orientação de descanso)\n");
        fprintf(f, "ossos_rosto %d", k->fbone_count);
        for (int b = 0; b < k->fbone_count; b++) fprintf(f, " %s", k->fbone_name[b]);
        fprintf(f, "\nossos_quadros %d\n", k->fbone_frames);
        for (int i = 0; i < k->fbone_frames; i++) {
            fprintf(f, "o %.6f", k->fbone_t[i]);
            const float* p = &k->fbone[(size_t)i * k->fbone_count * MB_FBONE_FLOATS];
            for (int c = 0; c < k->fbone_count * MB_FBONE_FLOATS; c++) fprintf(f, " %.6f", (double)p[c]);
            fputc('\n', f);
        }
    }
    fprintf(f, "palmas %d", k->clap_count);
    for (int i = 0; i < k->clap_count; i++) fprintf(f, " %.6f", k->clap[i]);
    fprintf(f, "\nflashes %d", k->flash_count);
    for (int i = 0; i < k->flash_count; i++) fprintf(f, " %.6f", k->flash[i]);
    fprintf(f, "\nfontes %d\n", k->source_count);
    for (int i = 0; i < k->source_count; i++) {
        const MbSource* s = &k->src[i];
        fprintf(f, "fonte %s tipo %d papel %d tamanho %d %d fps %.9f quadros %d offset %.9f escala %.9f lente %.3f video %s wav %s\n",
                s->name, s->kind, s->role, s->width, s->height, s->fps_nominal, s->frame_count, s->sync_offset, s->sync_scale,
                (double)s->lens_mm, mb_or_dash(s->video), mb_or_dash(s->wav));
    }
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (!ok) return snprintf(err, err_cap, "erro gravando %s", path), false;
    // each source's cameras and projected joints
    for (int i = 0; i < k->source_count; i++) {
        const MbSource* s = &k->src[i];
        if (!s->cam) continue;
        snprintf(path, sizeof path, "%s/%s.txt", dir, s->name);
        f = tl_fopen(path, "wb");
        if (!f) return snprintf(err, err_cap, "não abriu %s para gravar", path), false;
        fprintf(f, "tlmocap_camera 1\n");
        fprintf(f, "# k, tempo da fonte, tempo do take, câmera (pos, frente, direita, cima, meia largura e meia altura em tangente),\n");
        fprintf(f, "# depois u v (pixels, -1 -1 atrás da câmera) de cada junta da verdade, na ordem de 'juntas'.\n");
        fprintf(f, "fonte %s\nquadros %d\njuntas %d\n", s->name, s->frame_count, MBJ_COUNT);
        for (int q = 0; q < s->frame_count; q++) {
            double ts = q / s->fps_nominal;
            fprintf(f, "k %d %.9f %.9f", q, ts, s->sync_offset + s->sync_scale * ts);
            for (int c = 0; c < MB_CAM_FLOATS; c++) fprintf(f, " %.6f", (double)s->cam[(size_t)q * MB_CAM_FLOATS + c]);
            for (int c = 0; s->uv && c < MBJ_COUNT * 2; c++) fprintf(f, " %.3f", (double)s->uv[(size_t)q * MBJ_COUNT * 2 + c]);
            fputc('\n', f);
        }
        ok = !ferror(f);
        ok = fclose(f) == 0 && ok;
        if (!ok) return snprintf(err, err_cap, "erro gravando %s", path), false;
    }
    return true;
}

// Reads whitespace separated numbers from *p (advanced).
static double mb_num(char** p) {
    char* e = NULL;
    double v = strtod(*p, &e);
    if (e == *p) return NAN;
    *p = e;
    return v;
}
static void mb_word(char** p, char* out, size_t cap) {
    char* s = *p;
    while (*s == ' ' || *s == '\t') s++;
    size_t n = 0;
    while (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') {
        if (n + 1 < cap) out[n++] = *s;
        s++;
    }
    out[n] = 0;
    *p = s;
}

static bool mb_read_source_file(MbSource* s, const char* dir) {
    char path[MB_PATH_LEN * 2];
    snprintf(path, sizeof path, "%s/%s.txt", dir, s->name);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    size_t cap = 1 << 16;
    char* line = malloc(cap);
    int joints = MBJ_COUNT;
    bool ok = line != NULL;
    while (ok && fgets(line, (int)cap, f)) {
        char* p = line;
        char w[64];
        mb_word(&p, w, sizeof w);
        if (strcmp(w, "juntas") == 0) joints = (int)mb_num(&p);
        else if (strcmp(w, "quadros") == 0) {
            int n = (int)mb_num(&p);
            if (n != s->frame_count || n < 1) { ok = false; break; }
            free(s->cam);
            free(s->uv);
            s->cam = calloc((size_t)n * MB_CAM_FLOATS, sizeof(float));
            s->uv = calloc((size_t)n * MBJ_COUNT * 2, sizeof(float));
            ok = s->cam && s->uv;
        } else if (strcmp(w, "k") == 0 && s->cam) {
            int q = (int)mb_num(&p);
            if (q < 0 || q >= s->frame_count) continue;
            mb_num(&p), mb_num(&p);
            for (int c = 0; c < MB_CAM_FLOATS; c++) s->cam[(size_t)q * MB_CAM_FLOATS + c] = (float)mb_num(&p);
            for (int c = 0; c < joints * 2 && c < MBJ_COUNT * 2; c++) s->uv[(size_t)q * MBJ_COUNT * 2 + c] = (float)mb_num(&p);
        }
    }
    free(line);
    fclose(f);
    return ok && s->cam;
}

bool mb_take_read(MbTake* k, const char* dir, const char* file, bool with_cameras, char* err, size_t err_cap) {
    memset(k, 0, sizeof *k);
    char path[MB_PATH_LEN * 2];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return snprintf(err, err_cap, "não abriu %s", path), false;
    size_t cap = 1 << 16;
    char* line = malloc(cap);
    if (!line) {
        fclose(f);
        return snprintf(err, err_cap, "sem memória"), false;
    }
    bool ok = true, has_contact = false;
    int fi = 0, ri = 0, oi = 0, first = 1;
    while (ok && fgets(line, (int)cap, f)) {
        char* p = line;
        char w[MB_PATH_LEN];
        mb_word(&p, w, sizeof w);
        if (first) {
            first = 0;
            if (strncmp(w, "tlmocap_", 8) != 0) {
                snprintf(err, err_cap, "%s não é um arquivo do banco de mocap", path);
                ok = false;
            }
            continue;
        }
        if (!w[0] || w[0] == '#') continue;
        if (strcmp(w, "q") == 0) {
            if (fi >= k->frames || !k->joints) continue;
            k->t[fi] = mb_num(&p);
            for (int c = 0; c < k->joint_count * 3; c++) k->joints[(size_t)fi * k->joint_count * 3 + c] = (float)mb_num(&p);
            if (has_contact && k->contact) {
                k->contact[fi * 2] = (uint8_t)mb_num(&p);
                k->contact[fi * 2 + 1] = (uint8_t)mb_num(&p);
            }
            fi++;
        } else if (strcmp(w, "r") == 0) {
            if (ri >= k->face_frames || !k->face) continue;
            k->face_t[ri] = mb_num(&p);
            for (int c = 0; c < MB_FACE_COUNT; c++) k->face[(size_t)ri * MB_FACE_COUNT + c] = (float)mb_num(&p);
            ri++;
        } else if (strcmp(w, "o") == 0) {
            if (oi >= k->fbone_frames || !k->fbone) continue;
            k->fbone_t[oi] = mb_num(&p);
            for (int c = 0; c < k->fbone_count * MB_FBONE_FLOATS; c++) k->fbone[(size_t)oi * k->fbone_count * MB_FBONE_FLOATS + c] = (float)mb_num(&p);
            oi++;
        } else if (strcmp(w, "ossos_rosto") == 0) {
            int n = (int)mb_num(&p);
            if (n < 1 || n > MB_MAX_FACE_BONES) { ok = false; snprintf(err, err_cap, "ossos_rosto: %d", n); break; }
            k->fbone_count = n;
            for (int b = 0; b < n; b++) mb_word(&p, k->fbone_name[b], sizeof k->fbone_name[b]);
        } else if (strcmp(w, "ossos_quadros") == 0) {
            int n = (int)mb_num(&p);
            if (n < 1 || k->fbone_count < 1) continue;
            k->fbone_frames = n;
            k->fbone_t = calloc((size_t)n, sizeof(double));
            k->fbone = calloc((size_t)n * k->fbone_count * MB_FBONE_FLOATS, sizeof(float));
            ok = k->fbone_t && k->fbone;
        } else if (strcmp(w, "cena") == 0) {
            mb_word(&p, k->scene, sizeof k->scene);
        } else if (strcmp(w, "duracao") == 0) {
            k->duration = mb_num(&p);
        } else if (strcmp(w, "chao") == 0) {
            k->ground_z = (float)mb_num(&p);
        } else if (strcmp(w, "juntas") == 0) {
            int n = (int)mb_num(&p);
            if (n < 1 || n > MB_MAX_JOINTS) { ok = false; snprintf(err, err_cap, "juntas: %d", n); break; }
            k->joint_count = n;
            for (int j = 0; j < n; j++) {
                char nm[64];
                mb_word(&p, nm, sizeof nm);
                k->joint_id[j] = mb_joint_find(nm);
            }
        } else if (strcmp(w, "quadros") == 0) {
            int n = (int)mb_num(&p);
            char w2[32];
            mb_word(&p, w2, sizeof w2);
            has_contact = strcmp(w2, "contatos") == 0 && mb_num(&p) > 0.5;
            if (n < 1 || k->joint_count < 1) { ok = false; snprintf(err, err_cap, "quadros: %d", n); break; }
            k->frames = n;
            k->t = calloc((size_t)n, sizeof(double));
            k->joints = calloc((size_t)n * k->joint_count * 3, sizeof(float));
            k->contact = has_contact ? calloc((size_t)n * 2, 1) : NULL;
            ok = k->t && k->joints && (!has_contact || k->contact);
        } else if (strcmp(w, "rosto") == 0) {
            int n = (int)mb_num(&p);
            if (n < 1) continue;
            k->face_frames = n;
            k->face_t = calloc((size_t)n, sizeof(double));
            k->face = calloc((size_t)n * MB_FACE_COUNT, sizeof(float));
            ok = k->face_t && k->face;
        } else if (strcmp(w, "palmas") == 0 || strcmp(w, "flashes") == 0) {
            bool clap = w[0] == 'p';
            int n = (int)mb_num(&p);
            if (n > 16) n = 16;
            for (int i = 0; i < n; i++) (clap ? k->clap : k->flash)[i] = mb_num(&p);
            if (clap) k->clap_count = n > 0 ? n : 0;
            else k->flash_count = n > 0 ? n : 0;
        } else if (strcmp(w, "fonte") == 0) {
            if (k->source_count >= MB_MAX_SOURCES) continue;
            MbSource* s = &k->src[k->source_count++];
            mb_word(&p, s->name, sizeof s->name);
            s->sync_scale = 1.0;
            for (;;) {
                char key[32];
                mb_word(&p, key, sizeof key);
                if (!key[0]) break;
                if (strcmp(key, "tipo") == 0) s->kind = (int)mb_num(&p);
                else if (strcmp(key, "papel") == 0) s->role = (int)mb_num(&p);
                else if (strcmp(key, "tamanho") == 0) s->width = (int)mb_num(&p), s->height = (int)mb_num(&p);
                else if (strcmp(key, "fps") == 0) s->fps_nominal = mb_num(&p);
                else if (strcmp(key, "quadros") == 0) s->frame_count = (int)mb_num(&p);
                else if (strcmp(key, "offset") == 0) s->sync_offset = mb_num(&p);
                else if (strcmp(key, "escala") == 0) s->sync_scale = mb_num(&p);
                else if (strcmp(key, "lente") == 0) s->lens_mm = (float)mb_num(&p);
                else if (strcmp(key, "video") == 0 || strcmp(key, "wav") == 0) {
                    char* dst = key[0] == 'v' ? s->video : s->wav;
                    mb_word(&p, dst, MB_PATH_LEN);
                    if (strcmp(dst, "-") == 0) dst[0] = 0;
                } else mb_num(&p);
            }
        }
    }
    free(line);
    fclose(f);
    if (ok && (fi != k->frames || ri != k->face_frames || oi != k->fbone_frames)) {
        snprintf(err, err_cap, "%s cortado: %d de %d quadros, %d de %d do rosto", path, fi, k->frames, ri, k->face_frames);
        ok = false;
    }
    for (int i = 0; ok && with_cameras && i < k->source_count; i++)
        if (!mb_read_source_file(&k->src[i], dir)) {
            snprintf(err, err_cap, "câmeras de %s ilegíveis", k->src[i].name);
            ok = false;
        }
    if (!ok) mb_take_free(k);
    return ok;
}

// The interval of the frames around t on a time grid (ascending): i and the fraction toward i + 1.
static int mb_bracket(const double* tt, int n, double t, float* f) {
    if (n < 2 || t <= tt[0]) return *f = 0.0f, 0;
    if (t >= tt[n - 1]) return *f = 1.0f, n - 2;
    int lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        int m = (lo + hi) / 2;
        if (tt[m] <= t) lo = m;
        else hi = m;
    }
    double d = tt[lo + 1] - tt[lo];
    *f = d > 0.0 ? (float)((t - tt[lo]) / d) : 0.0f;
    return lo;
}

void mb_take_joints_at(const MbTake* k, double t, float* out, bool* has) {
    for (int j = 0; j < MBJ_COUNT; j++) has[j] = false;
    if (k->frames < 1 || !k->joints) return;
    float f = 0.0f;
    int i = k->frames > 1 ? mb_bracket(k->t, k->frames, t, &f) : 0;
    int i2 = k->frames > 1 ? i + 1 : i;
    for (int c = 0; c < k->joint_count; c++) {
        int j = k->joint_id[c];
        if (j < 0) continue;
        const float* a = &k->joints[((size_t)i * k->joint_count + c) * 3];
        const float* b = &k->joints[((size_t)i2 * k->joint_count + c) * 3];
        for (int e = 0; e < 3; e++) out[j * 3 + e] = a[e] + (b[e] - a[e]) * f;
        has[j] = true;
    }
}

void mb_take_face_at(const MbTake* k, double t, float* out) {
    for (int c = 0; c < MB_FACE_COUNT; c++) out[c] = 0.0f;
    if (k->face_frames < 1 || !k->face) return;
    float f = 0.0f;
    int i = k->face_frames > 1 ? mb_bracket(k->face_t, k->face_frames, t, &f) : 0;
    int i2 = k->face_frames > 1 ? i + 1 : i;
    for (int c = 0; c < MB_FACE_COUNT; c++) {
        float a = k->face[(size_t)i * MB_FACE_COUNT + c], b = k->face[(size_t)i2 * MB_FACE_COUNT + c];
        out[c] = a + (b - a) * f;
    }
}

bool mb_take_fbone_at(const MbTake* k, int b, double t, float* out) {
    if (b < 0 || b >= k->fbone_count || k->fbone_frames < 1 || !k->fbone) return false;
    float f = 0.0f;
    int i = k->fbone_frames > 1 ? mb_bracket(k->fbone_t, k->fbone_frames, t, &f) : 0;
    int i2 = k->fbone_frames > 1 ? i + 1 : i;
    const float* a = &k->fbone[((size_t)i * k->fbone_count + b) * MB_FBONE_FLOATS];
    const float* c = &k->fbone[((size_t)i2 * k->fbone_count + b) * MB_FBONE_FLOATS];
    for (int e = 0; e < 3; e++) out[e] = a[e] + (c[e] - a[e]) * f;
    quat_slerp(&a[3], &c[3], f, &out[3]);
    quat_normalize(&out[3]);
    return true;
}

// A face bone relative to the root: rotation conj(q_root) * q and position R_root^T (p - p_root).
static void mb_fbone_rel(const float* root, const float* bone, float q[4], float pos[3]) {
    float c[4];
    quat_conjugate(&root[3], c);
    quat_mul(c, &bone[3], q);
    vec3 d = v3(bone[0] - root[0], bone[1] - root[1], bone[2] - root[2]);
    vec3 r = mat4_mul_dir(mat4_from_quat(c), d);
    pos[0] = r.x, pos[1] = r.y, pos[2] = r.z;
}

// The angle between two rotations: of the quaternion conj(a) * b, 2 atan2(|xyz|, |w|) (exact near 0, unlike acos).
static double mb_quat_angle_deg(const float* a, const float* b) {
    double aw = a[0], ax = -a[1], ay = -a[2], az = -a[3];
    double w = aw * b[0] - ax * b[1] - ay * b[2] - az * b[3];
    double x = aw * b[1] + ax * b[0] + ay * b[3] - az * b[2];
    double y = aw * b[2] - ax * b[3] + ay * b[0] + az * b[1];
    double z = aw * b[3] + ax * b[2] - ay * b[1] + az * b[0];
    return 2.0 * atan2(sqrt(x * x + y * y + z * z), fabs(w)) * 180.0 / TL_PI;
}

bool mb_source_project(const MbSource* s, int f, const float p[3], float* u, float* v) {
    if (!s->cam || f < 0 || f >= s->frame_count) return false;
    const float* c = &s->cam[(size_t)f * MB_CAM_FLOATS];
    float d[3] = { p[0] - c[0], p[1] - c[1], p[2] - c[2] };
    float z = d[0] * c[3] + d[1] * c[4] + d[2] * c[5];
    if (!(z > 1e-4f) || !(c[12] > 0.0f) || !(c[13] > 0.0f)) return false;
    float sx = (d[0] * c[6] + d[1] * c[7] + d[2] * c[8]) / z / c[12];
    float sy = (d[0] * c[9] + d[1] * c[10] + d[2] * c[11]) / z / c[13];
    *u = (sx + 1.0f) * 0.5f * (float)s->width;
    *v = (1.0f - sy) * 0.5f * (float)s->height;
    return true;
}

// --- Metrics --------------------------------------------------------------------------------------------------------
static double mb_dist3(const float* a, const float* b) {
    double x = (double)a[0] - b[0], y = (double)a[1] - b[1], z = (double)a[2] - b[2];
    return sqrt(x * x + y * y + z * z);
}

double mb_mpjpe(const float* a, const float* b, int frames, int joints, int root) {
    if (frames < 1 || joints < 1) return -1.0;
    double sum = 0.0;
    long n = 0;
    for (int i = 0; i < frames; i++) {
        const float* pa = &a[(size_t)i * joints * 3];
        const float* pb = &b[(size_t)i * joints * 3];
        for (int j = 0; j < joints; j++) {
            float da[3], db[3];
            for (int e = 0; e < 3; e++) {
                da[e] = pa[j * 3 + e] - (root >= 0 ? pa[root * 3 + e] : 0.0f);
                db[e] = pb[j * 3 + e] - (root >= 0 ? pb[root * 3 + e] : 0.0f);
            }
            sum += mb_dist3(da, db);
            n++;
        }
    }
    return sum / (double)n;
}

// Largest eigenvector of a symmetric 4x4 (cyclic Jacobi).
static void mb_eig4_max(double A[4][4], double v[4]) {
    double V[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
    for (int sweep = 0; sweep < 50; sweep++) {
        double off = 0.0;
        for (int p = 0; p < 4; p++)
            for (int q = p + 1; q < 4; q++) off += A[p][q] * A[p][q];
        if (off < 1e-30) break;
        for (int p = 0; p < 4; p++)
            for (int q = p + 1; q < 4; q++) {
                if (fabs(A[p][q]) < 1e-300) continue;
                double theta = (A[q][q] - A[p][p]) / (2.0 * A[p][q]);
                double t = (theta >= 0 ? 1.0 : -1.0) / (fabs(theta) + sqrt(theta * theta + 1.0));
                double c = 1.0 / sqrt(t * t + 1.0), s = t * c;
                for (int k = 0; k < 4; k++) {
                    double akp = A[k][p], akq = A[k][q];
                    A[k][p] = c * akp - s * akq;
                    A[k][q] = s * akp + c * akq;
                }
                for (int k = 0; k < 4; k++) {
                    double apk = A[p][k], aqk = A[q][k];
                    A[p][k] = c * apk - s * aqk;
                    A[q][k] = s * apk + c * aqk;
                }
                for (int k = 0; k < 4; k++) {
                    double vkp = V[k][p], vkq = V[k][q];
                    V[k][p] = c * vkp - s * vkq;
                    V[k][q] = s * vkp + c * vkq;
                }
            }
    }
    int best = 0;
    for (int i = 1; i < 4; i++)
        if (A[i][i] > A[best][best]) best = i;
    for (int i = 0; i < 4; i++) v[i] = V[i][best];
}

void mb_procrustes(const float* a, const float* b, int n, float R[9], float* s, float t[3]) {
    double ca[3] = { 0, 0, 0 }, cb[3] = { 0, 0, 0 };
    for (int i = 0; i < n; i++)
        for (int e = 0; e < 3; e++) ca[e] += a[i * 3 + e], cb[e] += b[i * 3 + e];
    for (int e = 0; e < 3; e++) ca[e] /= (n > 0 ? n : 1), cb[e] /= (n > 0 ? n : 1);
    double S[3][3] = { { 0 } }, aa = 0.0;
    for (int i = 0; i < n; i++) {
        double x[3], y[3];
        for (int e = 0; e < 3; e++) x[e] = a[i * 3 + e] - ca[e], y[e] = b[i * 3 + e] - cb[e];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) S[r][c] += x[r] * y[c];
        aa += x[0] * x[0] + x[1] * x[1] + x[2] * x[2];
    }
    // Horn's quaternion: the rotation taking a onto b is the top eigenvector of N
    double N[4][4] = {
        { S[0][0] + S[1][1] + S[2][2], S[1][2] - S[2][1], S[2][0] - S[0][2], S[0][1] - S[1][0] },
        { S[1][2] - S[2][1], S[0][0] - S[1][1] - S[2][2], S[0][1] + S[1][0], S[2][0] + S[0][2] },
        { S[2][0] - S[0][2], S[0][1] + S[1][0], -S[0][0] + S[1][1] - S[2][2], S[1][2] + S[2][1] },
        { S[0][1] - S[1][0], S[2][0] + S[0][2], S[1][2] + S[2][1], -S[0][0] - S[1][1] + S[2][2] },
    };
    double q[4];
    mb_eig4_max(N, q);
    double w = q[0], x = q[1], y = q[2], z = q[3];
    double M[9] = {
        1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y),
        2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x),
        2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y),
    };
    // scale: sum of b . (R a) over sum of |a|^2 (both centered)
    double num = 0.0;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) num += M[r * 3 + c] * S[c][r];
    double sc = aa > 1e-20 ? num / aa : 1.0;
    for (int i = 0; i < 9; i++) R[i] = (float)M[i];
    *s = (float)sc;
    for (int r = 0; r < 3; r++) t[r] = (float)(cb[r] - sc * (M[r * 3] * ca[0] + M[r * 3 + 1] * ca[1] + M[r * 3 + 2] * ca[2]));
}

double mb_pa_mpjpe(const float* a, const float* b, int frames, int joints) {
    if (frames < 1 || joints < 3) return -1.0;
    double sum = 0.0;
    float* m = malloc((size_t)joints * 3 * sizeof(float));
    if (!m) return -1.0;
    for (int i = 0; i < frames; i++) {
        const float* pa = &a[(size_t)i * joints * 3];
        const float* pb = &b[(size_t)i * joints * 3];
        float R[9], s, t[3];
        mb_procrustes(pa, pb, joints, R, &s, t);
        for (int j = 0; j < joints; j++) {
            const float* p = &pa[j * 3];
            for (int r = 0; r < 3; r++) m[j * 3 + r] = s * (R[r * 3] * p[0] + R[r * 3 + 1] * p[1] + R[r * 3 + 2] * p[2]) + t[r];
            sum += mb_dist3(&m[j * 3], &pb[j * 3]);
        }
    }
    free(m);
    return sum / ((double)frames * joints);
}

double mb_jerk(const float* x, int frames, int joints, double rate) {
    if (frames < 4) return -1.0;
    double sum = 0.0, r3 = rate * rate * rate;
    for (int i = 0; i + 3 < frames; i++)
        for (int j = 0; j < joints; j++) {
            double d2 = 0.0;
            for (int e = 0; e < 3; e++) {
                double v = x[((size_t)(i + 3) * joints + j) * 3 + e] - 3.0 * x[((size_t)(i + 2) * joints + j) * 3 + e] +
                           3.0 * x[((size_t)(i + 1) * joints + j) * 3 + e] - x[((size_t)i * joints + j) * 3 + e];
                d2 += v * v;
            }
            sum += sqrt(d2) * r3;
        }
    return sum / ((double)(frames - 3) * joints);
}

static double mb_accel_err(const float* a, const float* b, int frames, int joints, double rate) {
    if (frames < 3) return -1.0;
    double sum = 0.0;
    for (int i = 0; i + 2 < frames; i++)
        for (int j = 0; j < joints; j++) {
            double d2 = 0.0;
            for (int e = 0; e < 3; e++) {
                size_t k0 = ((size_t)i * joints + j) * 3 + e, k1 = k0 + (size_t)joints * 3, k2 = k1 + (size_t)joints * 3;
                double aa = a[k2] - 2.0 * a[k1] + a[k0], bb = b[k2] - 2.0 * b[k1] + b[k0];
                d2 += (aa - bb) * (aa - bb);
            }
            sum += sqrt(d2) * rate * rate;
        }
    return sum / ((double)(frames - 2) * joints);
}

// Root relative positions, each coordinate's mean removed: frames rows of joints*3 (positions, not speeds: white noise
// in a result would drown the speeds' correlation).
static double* mb_centered(const float* x, int frames, int joints) {
    if (frames < 3) return NULL;
    int w = joints * 3;
    double* v = malloc((size_t)frames * w * sizeof(double));
    if (!v) return NULL;
    for (int i = 0; i < frames; i++)
        for (int k = 0; k < w; k++) v[(size_t)i * w + k] = x[(size_t)i * w + k] - x[(size_t)i * w + k % 3];
    for (int c = 0; c < w; c++) {
        double m = 0.0;
        for (int i = 0; i < frames; i++) m += v[(size_t)i * w + c];
        m /= frames;
        for (int i = 0; i < frames; i++) v[(size_t)i * w + c] -= m;
    }
    return v;
}

double mb_lag(const float* a, const float* b, int frames, int joints, double rate, double max_lag, double* confidence) {
    if (confidence) *confidence = 0.0;
    int maxl = (int)ceil(max_lag * rate);
    if (frames < 2 * maxl + 8) maxl = (frames - 8) / 2;
    if (maxl < 1) return 0.0;
    double* va = mb_centered(a, frames, joints);
    double* vb = mb_centered(b, frames, joints);
    if (!va || !vb) {
        free(va), free(vb);
        return 0.0;
    }
    int n = frames, w = joints * 3;
    double* c = malloc((size_t)(2 * maxl + 1) * sizeof(double));
    if (!c) {
        free(va), free(vb);
        return 0.0;
    }
    int best = 0;
    for (int L = -maxl; L <= maxl; L++) {
        double ab = 0.0, aa = 0.0, bb = 0.0;
        for (int i = maxl; i < n - maxl; i++) {
            const double* pa = &va[(size_t)(i + L) * w];
            const double* pb = &vb[(size_t)i * w];
            for (int k = 0; k < w; k++) ab += pa[k] * pb[k], aa += pa[k] * pa[k], bb += pb[k] * pb[k];
        }
        c[L + maxl] = aa > 0.0 && bb > 0.0 ? ab / sqrt(aa * bb) : 0.0;
        if (c[L + maxl] > c[best]) best = L + maxl;
    }
    double off = 0.0;
    if (best > 0 && best < 2 * maxl) { // parabola through the peak
        double y0 = c[best - 1], y1 = c[best], y2 = c[best + 1], den = y0 - 2.0 * y1 + y2;
        if (fabs(den) > 1e-12) off = 0.5 * (y0 - y2) / den;
    }
    if (confidence) *confidence = c[best] > 0.0 ? c[best] : 0.0;
    double lag = ((best - maxl) + off) / rate;
    free(c), free(va), free(vb);
    return lag;
}

void mb_metrics_compute(const MbTake* truth, const MbTake* result, MbMetrics* m) {
    memset(m, 0, sizeof *m);
    m->mpjpe_world_mm = m->mpjpe_mm = m->pa_mpjpe_mm = m->pck_100mm = -1.0;
    m->jerk_result = m->jerk_truth = m->accel_err = -1.0;
    m->foot_slide_cm = m->foot_slide_truth_cm = -1.0;
    m->face_mae = m->face_rmse = m->face_max = -1.0;
    m->lag_ms = 0.0;
    // the joints both have, on the truth's grid inside the result's span
    int cols[MBJ_COUNT], ids[MBJ_COUNT], nj = 0;
    for (int c = 0; c < truth->joint_count; c++) {
        int j = truth->joint_id[c];
        if (j < 0) continue;
        for (int d = 0; d < result->joint_count; d++)
            if (result->joint_id[d] == j) {
                cols[nj] = c, ids[nj] = j, nj++;
                break;
            }
    }
    int i0 = -1, i1 = -1;
    if (nj > 0 && truth->frames > 0 && result->frames > 0) {
        double lo = result->t[0] - 1e-9, hi = result->t[result->frames - 1] + 1e-9;
        for (int i = 0; i < truth->frames; i++)
            if (truth->t[i] >= lo && truth->t[i] <= hi) {
                if (i0 < 0) i0 = i;
                i1 = i;
            }
    }
    int nf = i0 >= 0 ? i1 - i0 + 1 : 0;
    float* A = nf > 0 ? malloc((size_t)nf * nj * 3 * sizeof(float)) : NULL;
    float* B = nf > 0 ? malloc((size_t)nf * nj * 3 * sizeof(float)) : NULL;
    if (A && B) {
        float out[MBJ_COUNT * 3];
        bool has[MBJ_COUNT];
        for (int i = 0; i < nf; i++) {
            mb_take_joints_at(result, truth->t[i0 + i], out, has);
            for (int c = 0; c < nj; c++)
                for (int e = 0; e < 3; e++) {
                    A[((size_t)i * nj + c) * 3 + e] = out[ids[c] * 3 + e];
                    B[((size_t)i * nj + c) * 3 + e] = truth->joints[((size_t)(i0 + i) * truth->joint_count + cols[c]) * 3 + e];
                }
        }
        m->frames = nf, m->joints = nj;
        int root = -1;
        for (int c = 0; c < nj; c++)
            if (ids[c] == MBJ_HIPS) root = c;
        m->mpjpe_world_mm = 1000.0 * mb_mpjpe(A, B, nf, nj, -1);
        m->mpjpe_mm = root >= 0 ? 1000.0 * mb_mpjpe(A, B, nf, nj, root) : -1.0;
        m->pa_mpjpe_mm = nj >= 3 ? 1000.0 * mb_pa_mpjpe(A, B, nf, nj) : -1.0;
        long in = 0;
        for (size_t k = 0; k < (size_t)nf * nj; k++) in += mb_dist3(&A[k * 3], &B[k * 3]) <= 0.1;
        m->pck_100mm = (double)in / ((double)nf * nj);
        double rate = truth->frames > 1 ? (truth->frames - 1) / (truth->t[truth->frames - 1] - truth->t[0]) : 0.0;
        if (rate > 0.0) {
            m->jerk_result = mb_jerk(A, nf, nj, rate);
            m->jerk_truth = mb_jerk(B, nf, nj, rate);
            m->accel_err = mb_accel_err(A, B, nf, nj, rate);
            m->lag_ms = 1000.0 * mb_lag(A, B, nf, nj, rate, 0.25, &m->lag_confidence);
        }
        // the feet during the true contacts: horizontal travel per contact span
        if (truth->contact) {
            double sum_r = 0.0, sum_t = 0.0;
            int spans = 0;
            for (int s = 0; s < 2; s++) {
                int fj = s == 0 ? MBJ_L_FOOT : MBJ_R_FOOT, c = -1;
                for (int q = 0; q < nj; q++)
                    if (ids[q] == fj) c = q;
                if (c < 0) continue;
                int i = 0;
                while (i < nf) {
                    if (!truth->contact[(i0 + i) * 2 + s]) { i++; continue; }
                    int e = i;
                    double tr = 0.0, tt = 0.0;
                    while (e + 1 < nf && truth->contact[(i0 + e + 1) * 2 + s]) {
                        const float* a0 = &A[((size_t)e * nj + c) * 3];
                        const float* a1 = &A[((size_t)(e + 1) * nj + c) * 3];
                        const float* b0 = &B[((size_t)e * nj + c) * 3];
                        const float* b1 = &B[((size_t)(e + 1) * nj + c) * 3];
                        tr += hypot((double)a1[0] - a0[0], (double)a1[1] - a0[1]);
                        tt += hypot((double)b1[0] - b0[0], (double)b1[1] - b0[1]);
                        e++;
                    }
                    if (e > i) sum_r += tr, sum_t += tt, spans++;
                    i = e + 1;
                }
            }
            m->contacts = spans;
            if (spans > 0) m->foot_slide_cm = 100.0 * sum_r / spans, m->foot_slide_truth_cm = 100.0 * sum_t / spans;
        }
    }
    free(A);
    free(B);
    // the face
    if (truth->face_frames > 0 && result->face_frames > 0) {
        double lo = result->face_t[0] - 1e-9, hi = result->face_t[result->face_frames - 1] + 1e-9;
        double sa = 0.0, s2 = 0.0, mx = 0.0;
        long n = 0;
        float out[MB_FACE_COUNT];
        int frames = 0;
        for (int i = 0; i < truth->face_frames; i++) {
            if (truth->face_t[i] < lo || truth->face_t[i] > hi) continue;
            mb_take_face_at(result, truth->face_t[i], out);
            for (int c = 0; c < MB_FACE_COUNT; c++) {
                double d = fabs((double)out[c] - truth->face[(size_t)i * MB_FACE_COUNT + c]);
                sa += d, s2 += d * d, n++;
                if (d > mx) mx = d;
            }
            frames++;
        }
        if (n > 0) m->face_mae = sa / n, m->face_rmse = sqrt(s2 / n), m->face_max = mx, m->face_frames = frames;
    }
    // the face bones (by name), relative to the first bone (the head); the head in the world
    m->fbone_rot_deg = m->fbone_rot_max_deg = m->fbone_pos_mm = m->fbone_pos_max_mm = -1.0;
    m->fhead_rot_deg = m->fhead_pos_mm = -1.0;
    if (truth->fbone_count > 1 && result->fbone_count > 0 && truth->fbone_frames > 0 && result->fbone_frames > 0) {
        int map[MB_MAX_FACE_BONES], matched = 0;
        for (int b = 0; b < truth->fbone_count; b++) {
            map[b] = -1;
            for (int c = 0; c < result->fbone_count; c++)
                if (strcmp(truth->fbone_name[b], result->fbone_name[c]) == 0) map[b] = c;
            if (b > 0 && map[b] >= 0) matched++;
        }
        double lo = result->fbone_t[0] - 1e-9, hi = result->fbone_t[result->fbone_frames - 1] + 1e-9;
        double sr = 0.0, sp = 0.0, mr = 0.0, mp = 0.0, hr = 0.0, hp = 0.0;
        long n = 0, nh = 0;
        int frames = 0;
        for (int i = 0; map[0] >= 0 && i < truth->fbone_frames; i++) {
            double t = truth->fbone_t[i];
            if (t < lo || t > hi) continue;
            const float* troot = &truth->fbone[(size_t)i * truth->fbone_count * MB_FBONE_FLOATS];
            float rroot[MB_FBONE_FLOATS];
            mb_take_fbone_at(result, map[0], t, rroot);
            hr += mb_quat_angle_deg(&troot[3], &rroot[3]);
            hp += 1000.0 * mb_dist3(troot, rroot);
            nh++;
            for (int b = 1; b < truth->fbone_count; b++) {
                if (map[b] < 0) continue;
                float rb[MB_FBONE_FLOATS], qt[4], pt[3], qr[4], pr[3];
                mb_take_fbone_at(result, map[b], t, rb);
                mb_fbone_rel(troot, &truth->fbone[((size_t)i * truth->fbone_count + b) * MB_FBONE_FLOATS], qt, pt);
                mb_fbone_rel(rroot, rb, qr, pr);
                double ar = mb_quat_angle_deg(qt, qr), dp = 1000.0 * mb_dist3(pt, pr);
                sr += ar, sp += dp, n++;
                if (ar > mr) mr = ar;
                if (dp > mp) mp = dp;
            }
            frames++;
        }
        m->fbones = matched;
        m->fbone_frames = frames;
        if (n > 0) m->fbone_rot_deg = sr / n, m->fbone_rot_max_deg = mr, m->fbone_pos_mm = sp / n, m->fbone_pos_max_mm = mp;
        if (nh > 0) m->fhead_rot_deg = hr / nh, m->fhead_pos_mm = hp / nh;
    }
    // the sync: each source by name, the error at the middle of its frames
    for (int i = 0; i < truth->source_count; i++) {
        const MbSource* ts = &truth->src[i];
        for (int j = 0; j < result->source_count; j++) {
            const MbSource* rs = &result->src[j];
            if (strcmp(ts->name, rs->name) != 0 || m->sync_sources >= MB_MAX_SOURCES) continue;
            double mid = ts->fps_nominal > 0.0 ? 0.5 * (ts->frame_count - 1) / ts->fps_nominal : 0.0;
            double e = (rs->sync_offset + rs->sync_scale * mid) - (ts->sync_offset + ts->sync_scale * mid);
            int k = m->sync_sources++;
            snprintf(m->sync_name[k], sizeof m->sync_name[k], "%s", ts->name);
            m->sync_err_ms[k] = 1000.0 * e;
            m->sync_err_frames[k] = e * ts->fps_nominal;
            m->sync_scale_err_ppm[k] = 1e6 * (rs->sync_scale - ts->sync_scale);
            if (fabs(m->sync_err_ms[k]) > m->sync_err_max_ms) m->sync_err_max_ms = fabs(m->sync_err_ms[k]);
            break;
        }
    }
}

static void mb_row(const char* name, double v, const char* unit, int dec) {
    if (v < 0.0 && strcmp(unit, "ms") != 0) printf("  %-38s %12s\n", name, "-");
    else printf("  %-38s %12.*f  %s\n", name, dec, v, unit);
}

void mb_metrics_print(const MbMetrics* m, const char* title) {
    printf("  --- %s ---\n", title ? title : "métricas");
    printf("  %-38s %12d  (%d juntas)\n", "quadros comparados", m->frames, m->joints);
    mb_row("MPJPE no mundo", m->mpjpe_world_mm, "mm", 1);
    mb_row("MPJPE (raiz alinhada)", m->mpjpe_mm, "mm", 1);
    mb_row("PA-MPJPE (Procrustes por quadro)", m->pa_mpjpe_mm, "mm", 1);
    mb_row("PCK a 10 cm", m->pck_100mm >= 0.0 ? 100.0 * m->pck_100mm : -1.0, "%", 1);
    mb_row("jerk do resultado", m->jerk_result, "m/s3", 1);
    mb_row("jerk da verdade", m->jerk_truth, "m/s3", 1);
    mb_row("erro de aceleração", m->accel_err, "m/s2", 2);
    mb_row("pé deslizando (por contato)", m->foot_slide_cm, "cm", 2);
    mb_row("  a própria verdade", m->foot_slide_truth_cm, "cm", 2);
    printf("  %-38s %12d\n", "contatos", m->contacts);
    mb_row("formas do rosto: erro médio", m->face_mae, "(0..1)", 4);
    mb_row("formas do rosto: RMS", m->face_rmse, "(0..1)", 4);
    mb_row("formas do rosto: maior", m->face_max, "(0..1)", 4);
    printf("  %-38s %12d  (%d quadros)\n", "ossos do rosto comparados", m->fbones, m->fbone_frames);
    mb_row("ossos do rosto: rotação média", m->fbone_rot_deg, "graus", 3);
    mb_row("ossos do rosto: maior rotação", m->fbone_rot_max_deg, "graus", 3);
    mb_row("ossos do rosto: posição média", m->fbone_pos_mm, "mm", 3);
    mb_row("ossos do rosto: maior posição", m->fbone_pos_max_mm, "mm", 3);
    mb_row("  a cabeça no mundo: rotação", m->fhead_rot_deg, "graus", 3);
    mb_row("  a cabeça no mundo: posição", m->fhead_pos_mm, "mm", 3);
    mb_row("atraso do movimento", m->lag_ms, "ms", 1);
    mb_row("  confiança", m->lag_confidence, "", 3);
    for (int i = 0; i < m->sync_sources; i++) {
        char nm[96];
        snprintf(nm, sizeof nm, "sincronia: %s", m->sync_name[i]);
        printf("  %-38s %12.2f  ms  (%.3f quadro, escala %+.0f ppm)\n", nm, m->sync_err_ms[i], m->sync_err_frames[i], m->sync_scale_err_ppm[i]);
    }
    if (m->sync_sources) mb_row("sincronia: maior erro", m->sync_err_max_ms, "ms", 2);
}
