// BVH (io_bvh.h, plan item AM13): the reader and the writer of the text file, the JSON beside it, and the bridge to a
// scene. The format is public and simple: a HIERARCHY of joints (OFFSET, CHANNELS, End Site) and a MOTION block with a
// row of numbers per frame.
#include "io_bvh.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "i18n.h"
#include "io_json.h"
#include "platform.h"
#include "scene.h"

void bvh_free(BvhClip* c) {
    if (!c) return;
    free(c->joints);
    free(c->motion);
    memset(c, 0, sizeof *c);
}

// --- Reading -----------------------------------------------------------------------------------------------------------------

typedef struct Lex {
    const char* p;
    const char* end;
    int line;
} Lex;

static bool lex_token(Lex* lx, char* out, size_t cap) {
    while (lx->p < lx->end && isspace((unsigned char)*lx->p)) {
        if (*lx->p == '\n') lx->line++;
        lx->p++;
    }
    if (lx->p >= lx->end) return false;
    size_t n = 0;
    while (lx->p < lx->end && !isspace((unsigned char)*lx->p)) {
        if (n + 1 < cap) out[n++] = *lx->p;
        lx->p++;
    }
    out[n] = 0;
    return true;
}

static bool ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

static bool lex_float(Lex* lx, float* out) {
    char tok[64];
    if (!lex_token(lx, tok, sizeof tok)) return false;
    char* e = NULL;
    *out = strtof(tok, &e);
    return e && e != tok && *e == 0;
}

static bool fail(char* err, size_t cap, const Lex* lx, const char* what) {
    if (err) snprintf(err, cap, tr("BVH: %s (linha %d)"), what, lx->line);
    return false;
}

static int channel_of(const char* tok) {
    static const char* const names[6] = { "Xposition", "Yposition", "Zposition", "Xrotation", "Yrotation", "Zrotation" };
    for (int i = 0; i < 6; i++)
        if (ieq(tok, names[i])) return i;
    return -1;
}

bool bvh_parse(const char* text, size_t len, BvhClip* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    Lex lx = { text, text + len, 1 };
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) lx.p += 3;
    char tok[256];
    if (!lex_token(&lx, tok, sizeof tok) || !ieq(tok, "HIERARCHY")) return fail(err, err_cap, &lx, tr("falta HIERARCHY"));
    int cap = 0, stack[256], depth = 0, current = -1;
    bool in_end = false;
    for (;;) {
        if (!lex_token(&lx, tok, sizeof tok)) {
            bvh_free(out);
            return fail(err, err_cap, &lx, tr("o arquivo acaba antes de MOTION"));
        }
        if (ieq(tok, "MOTION")) break;
        if (ieq(tok, "ROOT") || ieq(tok, "JOINT")) {
            if (out->joint_count >= cap) {
                cap = cap ? cap * 2 : 64;
                BvhJoint* j = realloc(out->joints, sizeof *j * (size_t)cap);
                if (!j) {
                    bvh_free(out);
                    return fail(err, err_cap, &lx, tr("sem memória"));
                }
                out->joints = j;
            }
            BvhJoint* j = &out->joints[out->joint_count];
            memset(j, 0, sizeof *j);
            // the name is the rest of the line (names with spaces: "Bip01 L Thigh")
            while (lx.p < lx.end && (*lx.p == ' ' || *lx.p == '\t')) lx.p++;
            size_t n = 0;
            while (lx.p < lx.end && *lx.p != '\n' && *lx.p != '\r' && *lx.p != '{') {
                if (n + 1 < sizeof j->name) j->name[n++] = *lx.p;
                lx.p++;
            }
            while (n > 0 && isspace((unsigned char)j->name[n - 1])) n--;
            j->name[n] = 0;
            j->parent = depth > 0 ? stack[depth - 1] : -1;
            if (ieq(tok, "ROOT") && out->joint_count > 0) {
                bvh_free(out);
                return fail(err, err_cap, &lx, tr("mais de uma raiz"));
            }
            current = out->joint_count++;
            in_end = false;
        } else if (ieq(tok, "End")) {
            if (!lex_token(&lx, tok, sizeof tok) || current < 0) {
                bvh_free(out);
                return fail(err, err_cap, &lx, tr("End Site fora de uma junta"));
            }
            in_end = true;
        } else if (ieq(tok, "{")) {
            if (depth >= 256) {
                bvh_free(out);
                return fail(err, err_cap, &lx, tr("hierarquia funda demais"));
            }
            stack[depth++] = in_end ? -2 : current;
        } else if (ieq(tok, "}")) {
            if (depth <= 0) {
                bvh_free(out);
                return fail(err, err_cap, &lx, tr("chave fechada a mais"));
            }
            depth--;
            in_end = false;
            current = -1;
            for (int d = depth - 1; d >= 0 && current < 0; d--)
                if (stack[d] >= 0) current = stack[d];
        } else if (ieq(tok, "OFFSET")) {
            float v[3];
            if (current < 0 && !in_end) {
                bvh_free(out);
                return fail(err, err_cap, &lx, tr("OFFSET fora de uma junta"));
            }
            if (!lex_float(&lx, &v[0]) || !lex_float(&lx, &v[1]) || !lex_float(&lx, &v[2])) {
                bvh_free(out);
                return fail(err, err_cap, &lx, tr("OFFSET sem três números"));
            }
            // inside an End Site the offset closes the joint the site belongs to: the last joint opened
            int owner = -1;
            if (depth > 0 && stack[depth - 1] == -2) {
                for (int d = depth - 2; d >= 0 && owner < 0; d--)
                    if (stack[d] >= 0) owner = stack[d];
                if (owner >= 0) {
                    out->joints[owner].has_end = true;
                    memcpy(out->joints[owner].end_offset, v, sizeof v);
                }
            } else if (current >= 0) memcpy(out->joints[current].offset, v, sizeof v);
        } else if (ieq(tok, "CHANNELS")) {
            float n = 0;
            if (current < 0 || !lex_float(&lx, &n) || n < 0 || n > 6) {
                bvh_free(out);
                return fail(err, err_cap, &lx, tr("CHANNELS inválido"));
            }
            BvhJoint* j = &out->joints[current];
            j->channel_count = (int)n;
            j->channel_start = out->channel_total;
            for (int k = 0; k < j->channel_count; k++) {
                int ch = lex_token(&lx, tok, sizeof tok) ? channel_of(tok) : -1;
                if (ch < 0) {
                    bvh_free(out);
                    return fail(err, err_cap, &lx, tr("canal desconhecido"));
                }
                j->channels[k] = (unsigned char)ch;
            }
            out->channel_total += j->channel_count;
        } else {
            bvh_free(out);
            return fail(err, err_cap, &lx, tr("palavra inesperada na hierarquia"));
        }
    }
    if (out->joint_count == 0 || depth != 0) {
        bvh_free(out);
        return fail(err, err_cap, &lx, tr("hierarquia vazia ou sem fechar"));
    }
    float frames = 0, dt = 0;
    if (!lex_token(&lx, tok, sizeof tok) || !ieq(tok, "Frames:") || !lex_float(&lx, &frames) || frames < 0) {
        bvh_free(out);
        return fail(err, err_cap, &lx, tr("falta Frames:"));
    }
    char tok2[64];
    if (!lex_token(&lx, tok, sizeof tok) || !ieq(tok, "Frame") || !lex_token(&lx, tok2, sizeof tok2) || !ieq(tok2, "Time:") || !lex_float(&lx, &dt)) {
        bvh_free(out);
        return fail(err, err_cap, &lx, tr("falta Frame Time:"));
    }
    out->frame_count = (int)frames;
    out->frame_time = dt;
    size_t total = (size_t)out->frame_count * (size_t)out->channel_total;
    out->motion = total ? malloc(sizeof(float) * total) : NULL;
    if (total && !out->motion) {
        bvh_free(out);
        return fail(err, err_cap, &lx, tr("sem memória"));
    }
    for (size_t i = 0; i < total; i++)
        if (!lex_float(&lx, &out->motion[i])) {
            bvh_free(out);
            return fail(err, err_cap, &lx, tr("faltam números no MOTION"));
        }
    return true;
}

bool bvh_load_file(const char* path, BvhClip* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        if (err) snprintf(err, err_cap, tr("Não foi possível abrir %s"), path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = size >= 0 ? malloc((size_t)size + 1) : NULL;
    bool ok = text && fread(text, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (!ok) {
        if (err) snprintf(err, err_cap, tr("Não foi possível abrir %s"), path);
        free(text);
        return false;
    }
    ok = bvh_parse(text, (size_t)size, out, err, err_cap);
    free(text);
    return ok;
}

// --- Writing -----------------------------------------------------------------------------------------------------------------

typedef struct Buf {
    char* p;
    size_t len, cap;
    bool fail;
} Buf;

static void buf_add(Buf* b, const char* s) {
    size_t n = strlen(s);
    if (b->fail) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->len + n + 1) cap *= 2;
        char* p = realloc(b->p, cap);
        if (!p) {
            b->fail = true;
            return;
        }
        b->p = p, b->cap = cap;
    }
    memcpy(b->p + b->len, s, n + 1);
    b->len += n;
}

static void buf_float(Buf* b, float v) {
    char t[40];
    snprintf(t, sizeof t, "%.9g", (double)v); // 9 significant digits read back the same float
    buf_add(b, t);
}

static void buf_indent(Buf* b, int depth) {
    for (int i = 0; i < depth; i++) buf_add(b, "\t");
}

static void write_joint(Buf* b, const BvhClip* c, int j, int depth) {
    static const char* const names[6] = { "Xposition", "Yposition", "Zposition", "Xrotation", "Yrotation", "Zrotation" };
    const BvhJoint* jt = &c->joints[j];
    buf_indent(b, depth);
    buf_add(b, jt->parent < 0 ? "ROOT " : "JOINT ");
    buf_add(b, jt->name);
    buf_add(b, "\n");
    buf_indent(b, depth);
    buf_add(b, "{\n");
    buf_indent(b, depth + 1);
    buf_add(b, "OFFSET ");
    for (int k = 0; k < 3; k++) buf_float(b, jt->offset[k]), buf_add(b, k < 2 ? " " : "\n");
    buf_indent(b, depth + 1);
    char t[32];
    snprintf(t, sizeof t, "CHANNELS %d", jt->channel_count);
    buf_add(b, t);
    for (int k = 0; k < jt->channel_count; k++) buf_add(b, " "), buf_add(b, names[jt->channels[k]]);
    buf_add(b, "\n");
    for (int k = j + 1; k < c->joint_count; k++)
        if (c->joints[k].parent == j) write_joint(b, c, k, depth + 1);
    if (jt->has_end) {
        buf_indent(b, depth + 1);
        buf_add(b, "End Site\n");
        buf_indent(b, depth + 1);
        buf_add(b, "{\n");
        buf_indent(b, depth + 2);
        buf_add(b, "OFFSET ");
        for (int k = 0; k < 3; k++) buf_float(b, jt->end_offset[k]), buf_add(b, k < 2 ? " " : "\n");
        buf_indent(b, depth + 1);
        buf_add(b, "}\n");
    }
    buf_indent(b, depth);
    buf_add(b, "}\n");
}

char* bvh_write(const BvhClip* c, size_t* len) {
    Buf b = { 0 };
    if (!c || c->joint_count <= 0) return NULL;
    buf_add(&b, "HIERARCHY\n");
    write_joint(&b, c, 0, 0);
    buf_add(&b, "MOTION\n");
    char t[64];
    snprintf(t, sizeof t, "Frames: %d\n", c->frame_count);
    buf_add(&b, t);
    buf_add(&b, "Frame Time: ");
    buf_float(&b, c->frame_time);
    buf_add(&b, "\n");
    for (int f = 0; f < c->frame_count; f++)
        for (int k = 0; k < c->channel_total; k++) {
            buf_float(&b, c->motion[(size_t)f * (size_t)c->channel_total + (size_t)k]);
            buf_add(&b, k + 1 < c->channel_total ? " " : "\n");
        }
    if (b.fail) {
        free(b.p);
        return NULL;
    }
    if (len) *len = b.len;
    return b.p;
}

bool bvh_save_file(const BvhClip* c, const char* path, char* err, size_t err_cap) {
    size_t len = 0;
    char* text = bvh_write(c, &len);
    FILE* f = text ? tl_fopen(path, "wb") : NULL;
    bool ok = f && fwrite(text, 1, len, f) == len;
    if (f) fclose(f);
    free(text);
    if (!ok && err) snprintf(err, err_cap, tr("Não foi possível gravar %s"), path);
    return ok;
}

bool bvh_equal(const BvhClip* a, const BvhClip* b, char* why, size_t cap) {
    char local[8];
    if (!why) why = local, cap = sizeof local;
    why[0] = 0;
    if (a->joint_count != b->joint_count || a->channel_total != b->channel_total || a->frame_count != b->frame_count) {
        snprintf(why, cap, "juntas %d/%d, canais %d/%d, quadros %d/%d", a->joint_count, b->joint_count, a->channel_total, b->channel_total, a->frame_count,
                 b->frame_count);
        return false;
    }
    if (a->frame_time != b->frame_time) {
        snprintf(why, cap, "tempo de quadro %g/%g", (double)a->frame_time, (double)b->frame_time);
        return false;
    }
    for (int j = 0; j < a->joint_count; j++) {
        const BvhJoint* x = &a->joints[j];
        const BvhJoint* y = &b->joints[j];
        if (strcmp(x->name, y->name) != 0 || x->parent != y->parent || memcmp(x->offset, y->offset, sizeof x->offset) != 0 ||
            x->channel_count != y->channel_count || memcmp(x->channels, y->channels, (size_t)x->channel_count) != 0 || x->has_end != y->has_end ||
            (x->has_end && memcmp(x->end_offset, y->end_offset, sizeof x->end_offset) != 0)) {
            snprintf(why, cap, "junta %d (%s / %s)", j, x->name, y->name);
            return false;
        }
    }
    size_t total = (size_t)a->frame_count * (size_t)a->channel_total;
    for (size_t i = 0; i < total; i++)
        if (a->motion[i] != b->motion[i]) {
            snprintf(why, cap, "quadro %d canal %d: %.9g / %.9g", (int)(i / (size_t)a->channel_total), (int)(i % (size_t)a->channel_total), (double)a->motion[i],
                     (double)b->motion[i]);
            return false;
        }
    return true;
}

// --- The JSON beside the file -------------------------------------------------------------------------------------------------

void bvh_side_free(BvhSide* s) {
    if (!s) return;
    free(s->contacts);
    memset(s, 0, sizeof *s);
}

void bvh_side_path(const char* bvh_path, char* out, size_t cap) {
    snprintf(out, cap, "%s", bvh_path);
    char* dot = strrchr(out, '.');
    const char* slash = strrchr(out, '/');
    const char* back = strrchr(out, '\\');
    if (back && (!slash || back > slash)) slash = back;
    if (dot && (!slash || dot > slash)) *dot = 0;
    size_t n = strlen(out);
    snprintf(out + n, cap - n, ".json");
}

bool bvh_side_load(const char* bvh_path, BvhSide* out) {
    memset(out, 0, sizeof *out);
    char path[1100];
    bvh_side_path(bvh_path, path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = size >= 0 ? malloc((size_t)size + 1) : NULL;
    bool ok = text && fread(text, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    JsonDoc doc;
    char err[128];
    if (!ok || !json_parse(text, (size_t)size, &doc, err, sizeof err)) {
        free(text);
        return false;
    }
    const JsonValue* r = &doc.root;
    out->fps = (float)json_get_num(r, "fps", 0.0);
    out->frames = json_get_int(r, "quadros", 0);
    snprintf(out->skeleton, sizeof out->skeleton, "%s", json_get_str(r, "esqueleto", ""));
    snprintf(out->text, sizeof out->text, "%s", json_get_str(r, "texto", ""));
    out->seed = json_get_int(r, "semente", 0);
    snprintf(out->model, sizeof out->model, "%s", json_get_str(r, "modelo", ""));
    snprintf(out->version, sizeof out->version, "%s", json_get_str(r, "versao", ""));
    snprintf(out->license, sizeof out->license, "%s", json_get_str(r, "licenca", ""));
    out->generation_seconds = (float)json_get_num(r, "tempo_de_geracao", 0.0);
    const JsonValue* ct = json_get(r, "contatos");
    size_t n = json_len(ct);
    if (n > 0) {
        out->contacts = calloc(n, 2);
        if (out->contacts) {
            out->contact_frames = (int)n;
            for (size_t i = 0; i < n; i++) {
                const JsonValue* pair = json_at(ct, i);
                const JsonValue* l = json_at(pair, 0);
                const JsonValue* rr = json_at(pair, 1);
                out->contacts[2 * i] = (unsigned char)(json_bool(l, false) || json_num(l, 0.0) != 0.0);
                out->contacts[2 * i + 1] = (unsigned char)(json_bool(rr, false) || json_num(rr, 0.0) != 0.0);
            }
        }
    }
    json_free(&doc);
    free(text);
    return true;
}

bool bvh_side_save(const char* bvh_path, const BvhSide* s, char* err, size_t err_cap) {
    char path[1100];
    bvh_side_path(bvh_path, path, sizeof path);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    if (s->fps > 0.0f) jw_kfloat(&w, "fps", s->fps);
    if (s->frames > 0) jw_kint(&w, "quadros", s->frames);
    if (s->skeleton[0]) jw_kstr(&w, "esqueleto", s->skeleton);
    if (s->contacts && s->contact_frames > 0) {
        jw_key(&w, "contatos");
        jw_arr_begin(&w);
        for (int i = 0; i < s->contact_frames; i++) {
            jw_arr_begin(&w);
            jw_int(&w, s->contacts[2 * i] ? 1 : 0);
            jw_int(&w, s->contacts[2 * i + 1] ? 1 : 0);
            jw_arr_end(&w);
        }
        jw_arr_end(&w);
    }
    if (s->text[0]) jw_kstr(&w, "texto", s->text);
    if (s->seed) jw_kint(&w, "semente", s->seed);
    if (s->model[0]) jw_kstr(&w, "modelo", s->model);
    if (s->version[0]) jw_kstr(&w, "versao", s->version);
    if (s->license[0]) jw_kstr(&w, "licenca", s->license);
    if (s->generation_seconds > 0.0f) jw_kfloat(&w, "tempo_de_geracao", s->generation_seconds);
    jw_obj_end(&w);
    FILE* f = !w.fail ? tl_fopen(path, "wb") : NULL;
    bool ok = f && fwrite(w.buf, 1, w.len, f) == w.len;
    if (f) fclose(f);
    jw_free(&w);
    if (!ok && err) snprintf(err, err_cap, tr("Não foi possível gravar %s"), path);
    return ok;
}

// --- A clip and a scene ---------------------------------------------------------------------------------------------------------

typedef double M3[9]; // row major

static void m3_identity(M3 m) {
    memset(m, 0, sizeof(M3));
    m[0] = m[4] = m[8] = 1.0;
}
static void m3_mul(const M3 a, const M3 b, M3 out) {
    M3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[3 * i + j] = a[3 * i] * b[j] + a[3 * i + 1] * b[3 + j] + a[3 * i + 2] * b[6 + j];
    memcpy(out, r, sizeof r);
}
static void m3_transpose(const M3 a, M3 out) {
    M3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[3 * i + j] = a[3 * j + i];
    memcpy(out, r, sizeof r);
}
static void m3_vec(const M3 a, const double v[3], double out[3]) {
    double r[3];
    for (int i = 0; i < 3; i++) r[i] = a[3 * i] * v[0] + a[3 * i + 1] * v[1] + a[3 * i + 2] * v[2];
    memcpy(out, r, sizeof r);
}
static void m3_axis(int axis, double deg, M3 out) {
    double a = deg * 3.14159265358979323846 / 180.0, c = cos(a), s = sin(a);
    m3_identity(out);
    if (axis == 0) out[4] = c, out[5] = -s, out[7] = s, out[8] = c;
    else if (axis == 1) out[0] = c, out[2] = s, out[6] = -s, out[8] = c;
    else out[0] = c, out[1] = -s, out[3] = s, out[4] = c;
}

// The file's axes to Tlender's: (x, y, z) of a Y-up file is (x, -z, y).
static void axes_matrix(bool z_up, M3 out) {
    m3_identity(out);
    if (z_up) return;
    out[4] = 0.0, out[5] = -1.0, out[7] = 1.0, out[8] = 0.0;
}

// Every joint's place and orientation at a frame, in the file's axes and units (frame < 0: the rest pose).
static void frame_world(const BvhClip* c, int frame, M3* rot, double (*pos)[3]) {
    const float* row = frame >= 0 ? &c->motion[(size_t)frame * (size_t)c->channel_total] : NULL;
    for (int j = 0; j < c->joint_count; j++) {
        const BvhJoint* jt = &c->joints[j];
        double t[3] = { jt->offset[0], jt->offset[1], jt->offset[2] };
        M3 r;
        m3_identity(r);
        for (int k = 0; row && k < jt->channel_count; k++) {
            double v = row[jt->channel_start + k];
            int ch = jt->channels[k];
            if (ch <= BVH_ZPOS) t[ch] = v; // a position channel gives the joint's translation (it replaces the offset)
            else {
                M3 a;
                m3_axis(ch - BVH_XROT, v, a);
                m3_mul(r, a, r);
            }
        }
        if (jt->parent < 0) {
            memcpy(rot[j], r, sizeof(M3));
            memcpy(pos[j], t, sizeof t);
        } else {
            double w[3];
            m3_mul(rot[jt->parent], r, rot[j]);
            m3_vec(rot[jt->parent], t, w);
            for (int k = 0; k < 3; k++) pos[j][k] = pos[jt->parent][k] + w[k];
        }
    }
}

float bvh_import_scale(const BvhClip* c, const BvhImportOptions* opt) {
    if (opt && opt->scale > 0.0f) return opt->scale;
    if (!c || c->joint_count <= 0) return 1.0f;
    M3* rot = malloc(sizeof(M3) * (size_t)c->joint_count);
    double (*pos)[3] = malloc(sizeof *pos * (size_t)c->joint_count);
    float scale = 1.0f;
    if (rot && pos) {
        frame_world(c, -1, rot, pos);
        double lo[3] = { 1e30, 1e30, 1e30 }, hi[3] = { -1e30, -1e30, -1e30 };
        for (int j = 0; j < c->joint_count; j++)
            for (int k = 0; k < 3; k++) {
                if (pos[j][k] < lo[k]) lo[k] = pos[j][k];
                if (pos[j][k] > hi[k]) hi[k] = pos[j][k];
            }
        double size = 0.0;
        for (int k = 0; k < 3; k++)
            if (hi[k] - lo[k] > size) size = hi[k] - lo[k];
        if (size > 10.0) scale = 0.01f; // taller than 10 units: centimeters
    }
    free(rot);
    free(pos);
    return scale;
}

static mat4 m3_to_mat4(const M3 r, vec3 t) {
    mat4 m = mat4_identity();
    // mat4 is column major: m.m[col * 4 + row]
    for (int row = 0; row < 3; row++)
        for (int col = 0; col < 3; col++) m.m[col * 4 + row] = (float)r[3 * row + col];
    m.m[12] = t.x, m.m[13] = t.y, m.m[14] = t.z;
    return m;
}

static void mat4_rot_m3(mat4 m, M3 out) {
    // the rotation of a matrix, its scale taken out
    for (int col = 0; col < 3; col++) {
        double x = m.m[col * 4], y = m.m[col * 4 + 1], z = m.m[col * 4 + 2], l = sqrt(x * x + y * y + z * z);
        if (l < 1e-12) l = 1.0;
        out[col] = x / l, out[3 + col] = y / l, out[6 + col] = z / l;
    }
}

// Poses the armature's bones that have a joint (bone_of_joint) from the clip's frame and keys them. `order`: the
// armature's bones parents first; joint_of_bone: -1 for a bone without a joint.
static void pose_and_key(Scene* s, int object, Armature* a, const BvhClip* c, const int* order, const int* joint_of_bone, int frame, float scale, bool z_up,
                         M3* rot, double (*pos)[3], int scene_frame, int layer, bool key) {
    M3 C, Ct;
    axes_matrix(z_up, C);
    m3_transpose(C, Ct);
    frame_world(c, frame, rot, pos);
    for (int k = 0; k < a->bone_count; k++) {
        int bi = order[k];
        Bone* b = &a->bones[bi];
        mat4 chan = mat4_mul(mat4_translate(b->loc), mat4_mul(mat4_from_quat(b->quat), mat4_scale(b->scale)));
        mat4 natural = armature_local_to_pose(a, bi, chan);
        int j = joint_of_bone[bi];
        if (j < 0) {
            b->pose = natural;
            continue;
        }
        const BvhJoint* jt = &c->joints[j];
        bool moves = false;
        for (int q = 0; q < jt->channel_count; q++) moves = moves || jt->channels[q] <= BVH_ZPOS;
        // the joint's turn in Tlender's axes, on top of the bone's rest orientation
        M3 w, rest, full;
        m3_mul(C, rot[j], w);
        m3_mul(w, Ct, w);
        mat4_rot_m3(b->rest, rest);
        m3_mul(w, rest, full);
        vec3 loc, sc;
        mat4 r;
        mat4_decompose(natural, &loc, &r, &sc);
        if (moves) {
            double p[3];
            m3_vec(C, pos[j], p);
            loc = v3((float)(p[0] * scale), (float)(p[1] * scale), (float)(p[2] * scale));
        }
        mat4 pose = mat4_mul(m3_to_mat4(full, loc), mat4_scale(sc));
        vec3 old_loc = b->loc, old_scale = b->scale;
        armature_set_pose_matrix(a, bi, pose);
        b->scale = old_scale;
        if (!moves) b->loc = old_loc;
        b->pose = pose;
        if (key && jt->channel_count > 0) anim_key_bone(s, object, bi, (float)scene_frame, KEY_ROT | (moves ? KEY_LOC : 0), layer, 0);
    }
}

static int* bones_by_depth(const Armature* a) {
    int n = a->bone_count;
    int* order = malloc(sizeof *order * (size_t)(n > 0 ? n : 1) * 2);
    if (!order) return NULL;
    int* depth = order + n;
    for (int b = 0; b < n; b++) {
        int d = 0;
        for (int p = a->bones[b].parent; p >= 0 && d < n; p = a->bones[p].parent) d++;
        int at = b;
        for (; at > 0 && depth[at - 1] > d; at--) depth[at] = depth[at - 1], order[at] = order[at - 1];
        depth[at] = d, order[at] = b;
    }
    return order;
}

static int key_clip(Scene* s, int object, const BvhClip* c, const int* joint_of_bone, const BvhImportOptions* opt, int layer) {
    Armature* a = object_armature(s, &s->objects[object]);
    int* order = bones_by_depth(a);
    M3* rot = malloc(sizeof(M3) * (size_t)c->joint_count);
    double (*pos)[3] = malloc(sizeof *pos * (size_t)c->joint_count);
    int keyed = 0;
    if (order && rot && pos) {
        float scale = bvh_import_scale(c, opt);
        int start = opt && opt->frame_start ? opt->frame_start : 1;
        for (int f = 0; f < c->frame_count; f++) {
            // the bones without a joint and the layers below as they are at the frame
            if (layer > 0) anim_evaluate_scene(s, (float)(start + f));
            pose_and_key(s, object, a, c, order, joint_of_bone, f, scale, opt && opt->z_up, rot, pos, start + f, layer, true);
        }
        for (int b = 0; b < a->bone_count; b++) keyed += joint_of_bone[b] >= 0 && c->joints[joint_of_bone[b]].channel_count > 0;
        if (opt && opt->set_fps && c->frame_time > 1e-6f) s->fps = 1.0f / c->frame_time;
        if (c->frame_count > 0) {
            if (s->frame_end < start + c->frame_count - 1) s->frame_end = start + c->frame_count - 1;
        }
    }
    free(order);
    free(rot);
    free(pos);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return keyed;
}

int bvh_import(Scene* s, const BvhClip* c, const BvhImportOptions* opt, const char* name) {
    if (!s || !c || c->joint_count <= 0) return -1;
    int n = c->joint_count;
    M3* rot = malloc(sizeof(M3) * (size_t)n);
    double (*pos)[3] = malloc(sizeof *pos * (size_t)n);
    int* joint_of_bone = malloc(sizeof *joint_of_bone * (size_t)n);
    int object = rot && pos && joint_of_bone ? scene_add_armature(s, v3(0, 0, 0)) : -1;
    if (object < 0) {
        free(rot), free(pos), free(joint_of_bone);
        return -1;
    }
    if (name && name[0]) scene_rename_object(s, object, name);
    Armature* a = object_armature(s, &s->objects[object]);
    float scale = bvh_import_scale(c, opt);
    M3 C;
    axes_matrix(opt && opt->z_up, C);
    frame_world(c, -1, rot, pos);
    // the rest pose: every joint at the sum of the offsets down to it
    vec3* head = malloc(sizeof *head * (size_t)n);
    if (!head) {
        free(rot), free(pos), free(joint_of_bone);
        return -1;
    }
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (int j = 0; j < n; j++) {
        double p[3];
        m3_vec(C, pos[j], p);
        head[j] = v3((float)(p[0] * scale), (float)(p[1] * scale), (float)(p[2] * scale));
        lo = v3_min(lo, head[j]), hi = v3_max(hi, head[j]);
    }
    vec3 ext = v3_sub(hi, lo);
    float size = tl_maxf(ext.x, tl_maxf(ext.y, ext.z));
    if (!(size > 1e-6f)) size = 1.0f;
    a->bone_count = 0; // the bone a new armature comes with
    a->revision++;
    for (int j = 0; j < n; j++) {
        const BvhJoint* jt = &c->joints[j];
        // the bone points at its only child; with several, at their middle; a leaf at its End Site
        vec3 sum = v3(0, 0, 0);
        int kids = 0;
        for (int k = j + 1; k < n; k++)
            if (c->joints[k].parent == j) sum = v3_add(sum, head[k]), kids++;
        vec3 tail;
        if (kids > 0) tail = v3_scale(sum, 1.0f / (float)kids);
        else if (jt->has_end) {
            double e[3] = { jt->end_offset[0], jt->end_offset[1], jt->end_offset[2] }, w[3], t[3];
            m3_vec(rot[j], e, w);
            m3_vec(C, w, t);
            tail = v3_add(head[j], v3((float)(t[0] * scale), (float)(t[1] * scale), (float)(t[2] * scale)));
        } else tail = jt->parent >= 0 ? v3_add(head[j], v3_sub(head[j], head[jt->parent])) : v3_add(head[j], v3(0, 0, 0.1f * size));
        vec3 d = v3_sub(tail, head[j]);
        float len = v3_len(d);
        if (len < 0.02f * size) { // too short to tell a direction (a hub of mirrored children): a short bone pointing up, or along what it has
            vec3 dir = len > 1e-5f * size ? v3_scale(d, 1.0f / len) : v3(0, 0, 1);
            tail = v3_add(head[j], v3_scale(dir, 0.05f * size));
        }
        int b = armature_add_bone(a, jt->name[0] ? jt->name : "joint", head[j], tail);
        joint_of_bone[j] = b; // bones are added in the joints' order: bone j is joint j
        if (b >= 0 && jt->parent >= 0) armature_set_bone_parent(a, b, jt->parent, false);
    }
    a->active = 0;
    armature_update(a);
    int* map = malloc(sizeof *map * (size_t)(a->bone_count > 0 ? a->bone_count : 1));
    if (map) {
        for (int b = 0; b < a->bone_count; b++) map[b] = b < n ? b : -1;
        key_clip(s, object, c, map, opt, 0);
    }
    free(map), free(head), free(rot), free(pos), free(joint_of_bone);
    return object;
}

int bvh_matching_bones(const Scene* s, int object, const BvhClip* c) {
    if (!s || !c || object < 0 || object >= s->object_count) return 0;
    const Armature* a = object_armature((Scene*)s, &((Scene*)s)->objects[object]);
    int n = 0;
    for (int j = 0; a && j < c->joint_count; j++) n += armature_find_bone(a, c->joints[j].name) >= 0;
    return n;
}

int bvh_apply(Scene* s, int object, const BvhClip* c, const BvhImportOptions* opt, int layer) {
    if (!s || !c || object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count || s->layers[layer].lock) return 0;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || a->bone_count <= 0) return 0;
    int* map = malloc(sizeof *map * (size_t)a->bone_count);
    if (!map) return 0;
    int found = 0;
    for (int b = 0; b < a->bone_count; b++) map[b] = -1;
    for (int j = 0; j < c->joint_count; j++) {
        int b = armature_find_bone(a, c->joints[j].name);
        if (b >= 0 && map[b] < 0) map[b] = j, found++;
    }
    int keyed = found ? key_clip(s, object, c, map, opt, layer) : 0;
    free(map);
    return keyed;
}

// R = Rz(a) Rx(b) Ry(c): the angles in degrees.
static void euler_zxy(const M3 r, double out[3]) {
    const double deg = 180.0 / 3.14159265358979323846;
    double sb = r[7]; // row 2, column 1
    if (sb > 1.0) sb = 1.0;
    if (sb < -1.0) sb = -1.0;
    double a, b = asin(sb), c;
    if (fabs(sb) < 0.9999999) {
        a = atan2(-r[1], r[4]);
        c = atan2(-r[6], r[8]);
    } else { // looking straight up or down: the two other turns are one
        a = atan2(r[3], r[0]);
        c = 0.0;
    }
    out[0] = a * deg, out[1] = b * deg, out[2] = c * deg;
}

bool bvh_export(Scene* s, int object, int frame_start, int frame_end, const BvhExportOptions* opt, BvhClip* out) {
    memset(out, 0, sizeof *out);
    if (!s || object < 0 || object >= s->object_count || frame_end < frame_start) return false;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || a->bone_count <= 0) return false;
    float scale = opt && opt->scale > 0.0f ? opt->scale : 100.0f;
    bool deform_only = opt && opt->deform_only;
    int nb = a->bone_count;
    int* order = bones_by_depth(a);
    int* joint_of_bone = malloc(sizeof *joint_of_bone * (size_t)nb);
    int* bone_of_joint = malloc(sizeof *bone_of_joint * ((size_t)nb + 1));
    if (!order || !joint_of_bone || !bone_of_joint) {
        free(order), free(joint_of_bone), free(bone_of_joint);
        return false;
    }
    // the joints: the bones kept, parents first; a joint's parent is the nearest kept bone above
    int roots = 0, kept = 0;
    for (int b = 0; b < nb; b++) {
        joint_of_bone[b] = -1;
        if (deform_only && !a->bones[b].deform) continue;
        kept++;
        int p = a->bones[b].parent;
        while (p >= 0 && deform_only && !a->bones[p].deform) p = a->bones[p].parent;
        if (p < 0) roots++;
    }
    if (!kept) {
        free(order), free(joint_of_bone), free(bone_of_joint);
        return false;
    }
    bool extra_root = roots > 1;
    int nj = kept + (extra_root ? 1 : 0), frames = frame_end - frame_start + 1;
    out->joints = calloc((size_t)nj, sizeof *out->joints);
    if (out->joints) out->joint_count = nj;
    M3 C, Ct;
    axes_matrix(opt && opt->z_up, C);
    m3_transpose(C, Ct);
    int j = 0;
    if (extra_root && out->joints) {
        snprintf(out->joints[0].name, BVH_NAME_LEN, "Root");
        out->joints[0].parent = -1;
        bone_of_joint[0] = -1;
        j = 1;
    }
    // a file lists a joint, then everything below it, then its next sibling: the bones kept in that order
    int* eff_parent = malloc(sizeof *eff_parent * (size_t)nb);
    int* dfs = malloc(sizeof *dfs * (size_t)nb);
    int* stack = malloc(sizeof *stack * (size_t)nb);
    int dfs_n = 0;
    if (eff_parent && dfs && stack) {
        for (int b = 0; b < nb; b++) {
            int p = a->bones[b].parent;
            while (p >= 0 && deform_only && !a->bones[p].deform) p = a->bones[p].parent;
            eff_parent[b] = deform_only && !a->bones[b].deform ? -2 : p; // -2: not kept
        }
        int top = 0;
        for (int b = nb - 1; b >= 0; b--)
            if (eff_parent[b] == -1) stack[top++] = b;
        while (top > 0) {
            int b = stack[--top];
            dfs[dfs_n++] = b;
            for (int c = nb - 1; c >= 0; c--)
                if (eff_parent[c] == b && top < nb) stack[top++] = c;
        }
    }
    free(stack);
    if (!eff_parent || !dfs || dfs_n != kept) {
        free(eff_parent), free(dfs);
        free(order), free(joint_of_bone), free(bone_of_joint);
        bvh_free(out);
        return false;
    }
    for (int k = 0; out->joints && k < dfs_n; k++) {
        int b = dfs[k];
        int p = eff_parent[b];
        BvhJoint* jt = &out->joints[j];
        snprintf(jt->name, BVH_NAME_LEN, "%s", a->bones[b].name);
        jt->parent = p >= 0 ? joint_of_bone[p] : (extra_root ? 0 : -1);
        vec3 off = p >= 0 ? v3_sub(a->bones[b].head, a->bones[p].head) : a->bones[b].head;
        double ot[3] = { off.x, off.y, off.z }, of[3];
        m3_vec(Ct, ot, of);
        for (int q = 0; q < 3; q++) jt->offset[q] = (float)(of[q] * scale);
        joint_of_bone[b] = j;
        bone_of_joint[j] = b;
        j++;
    }
    free(eff_parent), free(dfs);
    size_t total = 0;
    if (out->joints) {
        // the channels: the root has position and rotation, the others rotation (Z X Y, the usual order)
        for (int q = 0; q < nj; q++) {
            BvhJoint* jt = &out->joints[q];
            int n = 0;
            bool top = jt->parent < 0 || (extra_root && jt->parent == 0); // it hangs from nothing: it carries its own place
            if (top) jt->channels[n++] = BVH_XPOS, jt->channels[n++] = BVH_YPOS, jt->channels[n++] = BVH_ZPOS;
            jt->channels[n++] = BVH_ZROT, jt->channels[n++] = BVH_XROT, jt->channels[n++] = BVH_YROT;
            jt->channel_count = n;
            jt->channel_start = out->channel_total;
            out->channel_total += n;
            // a leaf ends at its bone's tail
            bool leaf = true;
            for (int w = q + 1; w < nj; w++) leaf = leaf && out->joints[w].parent != q;
            int b = bone_of_joint[q];
            if (leaf && b >= 0) {
                vec3 e = v3_sub(a->bones[b].tail, a->bones[b].head);
                double et[3] = { e.x, e.y, e.z }, ef[3];
                m3_vec(Ct, et, ef);
                jt->has_end = true;
                for (int w = 0; w < 3; w++) jt->end_offset[w] = (float)(ef[w] * scale);
            }
        }
        out->frame_count = frames;
        out->frame_time = s->fps > 1e-6f ? 1.0f / s->fps : 1.0f / 24.0f;
        total = (size_t)frames * (size_t)out->channel_total;
        out->motion = calloc(total ? total : 1, sizeof(float));
    }
    M3* world = malloc(sizeof(M3) * (size_t)nj);
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!out->joints || !out->motion || !world || !anim_state_save(s, &st)) {
        free(order), free(joint_of_bone), free(bone_of_joint), free(world);
        bvh_free(out);
        return false;
    }
    for (int f = 0; f < frames; f++) {
        anim_evaluate_scene(s, (float)(frame_start + f));
        scene_update_world(s);
        float* row = &out->motion[(size_t)f * (size_t)out->channel_total];
        for (int q = 0; q < nj; q++) {
            const BvhJoint* jt = &out->joints[q];
            int b = bone_of_joint[q];
            if (b < 0) {
                m3_identity(world[q]);
                continue; // the added root: zeros
            }
            // the joint's turn from the rest pose, in the file's axes
            M3 pr, rr, rt, w;
            mat4_rot_m3(a->bones[b].pose, pr);
            mat4_rot_m3(a->bones[b].rest, rr);
            m3_transpose(rr, rt);
            m3_mul(pr, rt, w);
            m3_mul(Ct, w, w);
            m3_mul(w, C, world[q]);
            M3 local;
            if (jt->parent >= 0) {
                M3 pt;
                m3_transpose(world[jt->parent], pt);
                m3_mul(pt, world[q], local);
            } else memcpy(local, world[q], sizeof(M3));
            double e[3];
            euler_zxy(local, e);
            int at = jt->channel_start;
            if (jt->channel_count == 6) {
                vec3 h = bone_pose_head(&a->bones[b]);
                double ht[3] = { h.x, h.y, h.z }, hf[3];
                m3_vec(Ct, ht, hf);
                for (int w3 = 0; w3 < 3; w3++) row[at + w3] = (float)(hf[w3] * scale);
                at += 3;
            }
            row[at] = (float)e[0], row[at + 1] = (float)e[1], row[at + 2] = (float)e[2];
        }
    }
    free(order), free(joint_of_bone), free(bone_of_joint), free(world);
    anim_state_restore(s, &st);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return true;
}
