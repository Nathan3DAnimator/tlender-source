// Face animation from the RGB MoCap's face files onto shape keys (io_face_anim.h, plan RG item RG6).
#include "io_face_anim.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "face_rig.h"
#include "i18n.h"
#include "mocap_retarget.h"
#include "platform.h"
#include "shapekey.h"

void faceanim_free(FaceAnim* f) {
    if (!f) return;
    free(f->frame);
    free(f->seconds);
    free(f->value);
    free(f->has);
    free(f->reference);
    memset(f, 0, sizeof *f);
}

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

// The next line of the text (without its "\r\n"); NULL at the end.
static const char* next_line(const char** at, const char* end, size_t* len) {
    const char* s = *at;
    if (s >= end) return NULL;
    const char* e = s;
    while (e < end && *e != '\n') e++;
    *at = e < end ? e + 1 : end;
    while (e > s && (e[-1] == '\r')) e--;
    *len = (size_t)(e - s);
    return s;
}

// The fields of a line, split at sep (empty fields kept); returns how many (at most cap). Each copied into buf.
static int split(const char* line, size_t len, char sep, char (*buf)[64], int cap) {
    int n = 0;
    size_t i = 0;
    while (n < cap) {
        size_t k = 0;
        while (i < len && line[i] != sep) {
            if (k + 1 < 64) buf[n][k++] = line[i];
            i++;
        }
        while (k > 0 && isspace((unsigned char)buf[n][k - 1])) k--;
        buf[n][k] = 0;
        n++;
        if (i >= len) break;
        i++; // the separator
    }
    return n;
}

// A column's ARKit channel: the ARKit name, or Live Link's (the same with a capital first letter). -1.
static int channel_of(const char* name) {
    char n[64];
    snprintf(n, sizeof n, "%s", name);
    if (n[0]) n[0] = (char)tolower((unsigned char)n[0]);
    return face_arkit_find(n);
}

// "HH:MM:SS:FF.fff" (Live Link Face: frames on a 30 fps clock, the subframe in thousandths) in seconds; false if not one.
static bool timecode(const char* s, double* out) {
    int h, m, sec, ff = 0, frac = 0;
    if (sscanf(s, "%d:%d:%d:%d.%d", &h, &m, &sec, &ff, &frac) < 4) return false;
    *out = (double)h * 3600.0 + (double)m * 60.0 + (double)sec + ((double)ff + (double)frac / 1000.0) / 30.0;
    return true;
}

#define FA_MAX_COLS 96

bool faceanim_parse(const char* text, size_t len, FaceAnim* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    const char* at = text;
    const char* end = text + len;
    if (len >= 3 && (unsigned char)at[0] == 0xEF && (unsigned char)at[1] == 0xBB && (unsigned char)at[2] == 0xBF) at += 3; // BOM
    // '#' lines (the .txt), then the header
    const char* line;
    size_t ll = 0;
    bool txt = false;
    float fps = 0.0f;
    while ((line = next_line(&at, end, &ll)) != NULL) {
        if (ll == 0) continue;
        if (line[0] != '#') break;
        txt = true;
        for (size_t i = 0; i + 4 < ll; i++)
            if (strncmp(line + i, "fps=", 4) == 0 && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '#')) {
                fps = (float)atof(line + i + 4);
                break;
            }
    }
    if (!line) {
        set_err(err, err_cap, TR("Arquivo de rosto vazio."));
        return false;
    }
    static char cols[FA_MAX_COLS][64];
    char sep = memchr(line, '\t', ll) ? '\t' : ',';
    int ncol = split(line, ll, sep, cols, FA_MAX_COLS);
    int col_frame = -1, col_seconds = -1, col_state = -1, col_tc = -1;
    int chan[FA_MAX_COLS];
    int channels = 0;
    for (int i = 0; i < ncol; i++) {
        chan[i] = -1;
        if (strcmp(cols[i], "export_frame") == 0) col_frame = i;
        else if (strcmp(cols[i], "export_seconds") == 0) col_seconds = i;
        else if (strcmp(cols[i], "state") == 0) col_state = i;
        else if (strcmp(cols[i], "Timecode") == 0) col_tc = i;
        else if ((chan[i] = channel_of(cols[i])) >= 0) channels++;
    }
    bool live = col_tc >= 0 && col_frame < 0;
    if ((col_frame < 0 && !live) || channels == 0) {
        set_err(err, err_cap, TR("Não é um arquivo de rosto do RGB MoCap (.txt ARKit) nem um CSV do Live Link Face."));
        return false;
    }
    // the rows
    int cap = 0;
    const char* rows_at = at;
    while (next_line(&at, end, &ll)) cap++;
    at = rows_at;
    out->frame = malloc(sizeof(int) * (size_t)(cap + 1));
    out->seconds = malloc(sizeof(double) * (size_t)(cap + 1));
    out->value = calloc((size_t)cap + 1, sizeof *out->value);
    out->has = calloc((size_t)cap + 1, sizeof(bool));
    out->reference = calloc((size_t)cap + 1, sizeof(bool));
    if (!out->frame || !out->seconds || !out->value || !out->has || !out->reference) {
        faceanim_free(out);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    static char f[FA_MAX_COLS][64];
    int n = 0;
    while ((line = next_line(&at, end, &ll)) != NULL) {
        if (ll == 0 || line[0] == '#') continue;
        int nf = split(line, ll, sep, f, FA_MAX_COLS);
        double secs = 0.0;
        int frame = 0;
        if (live) {
            if (col_tc >= nf || !timecode(f[col_tc], &secs)) continue;
            frame = (int)floor(secs * 30.0 + 0.5);
        } else {
            if (col_frame >= nf || !f[col_frame][0]) continue;
            frame = atoi(f[col_frame]);
            secs = col_seconds >= 0 && col_seconds < nf && f[col_seconds][0] ? atof(f[col_seconds]) : (fps > 0 ? frame / fps : 0.0);
        }
        bool any = false;
        for (int i = 0; i < ncol && i < nf; i++) {
            if (chan[i] < 0 || !f[i][0]) continue;
            out->value[n][chan[i]] = (float)atof(f[i]);
            any = true;
        }
        out->frame[n] = frame;
        out->seconds[n] = secs;
        out->has[n] = any;
        out->reference[n] = col_state >= 0 && col_state < nf && strcmp(f[col_state], "reference") == 0;
        n++;
    }
    out->count = n;
    out->fps = live ? 0.0f : fps;
    out->live_link = live;
    out->channels = channels;
    (void)txt;
    if (!n) {
        faceanim_free(out);
        set_err(err, err_cap, TR("O arquivo de rosto não tem quadros."));
        return false;
    }
    return true;
}

bool faceanim_load(const char* path, FaceAnim* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível abrir %s."), path);
        return false;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0 || size > 256L * 1024 * 1024) {
        fclose(fp);
        set_err(err, err_cap, TR("Arquivo de rosto vazio."));
        return false;
    }
    char* text = malloc((size_t)size + 1);
    size_t got = text ? fread(text, 1, (size_t)size, fp) : 0;
    fclose(fp);
    if (!text) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    text[got] = 0;
    bool ok = faceanim_parse(text, got, out, err, err_cap);
    free(text);
    return ok;
}

bool faceanim_apply(Scene* s, int object, const FaceAnim* f, float fps, FaceAnimReport* rep, char* err, size_t err_cap) {
    FaceAnimReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    if (!s || !f || object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH || s->objects[object].mesh < 0) {
        set_err(err, err_cap, TR("Escolha uma malha com shape keys para receber o rosto."));
        return false;
    }
    Mesh* m = &s->meshes[s->objects[object].mesh];
    if (!m->sk || m->sk->count < 2) {
        set_err(err, err_cap, TR("A malha não tem shape keys."));
        return false;
    }
    // the map the video mocap's face uses (ARKit names and the known aliases), on this mesh only
    MrtFaceInfo fi;
    memset(&fi, 0, sizeof fi);
    fi.arm = -1;
    fi.meshes[0] = object;
    fi.mesh_count = 1;
    MrtProfile* p = calloc(1, sizeof *p);
    if (!p) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    mrt_profile_default(p);
    mrt_face_auto_map(s, &fi, p);
    // the keys the map reaches, each with the entries that drive it
    int key_of_entry[MRT_MAP_MAX];
    bool* key_used = calloc((size_t)m->sk->count, sizeof(bool));
    if (!key_used) {
        free(p);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    for (int i = 0; i < p->map_count; i++) {
        key_of_entry[i] = -1;
        if (p->map[i].kind != MRT_FT_KEY || !p->map[i].on || p->map[i].src < 0 || p->map[i].src >= FACEANIM_CHANNELS) continue;
        int k = shapekey_find(m, p->map[i].target);
        if (k <= 0 || k >= m->sk->count) continue;
        key_of_entry[i] = k;
        if (!key_used[k]) rep->matched++;
        key_used[k] = true;
    }
    if (!rep->matched) {
        free(key_used);
        free(p);
        set_err(err, err_cap, TR("Nenhuma shape key da malha tem nome ARKit (ou um nome conhecido como o do VRM)."));
        return false;
    }
    float use_fps = fps > 0.0f ? fps : (f->fps > 0.0f ? f->fps : s->fps);
    bool by_time = f->live_link || (f->fps > 0.0f && fabsf(f->fps - use_fps) > 1e-3f);
    float* kv = calloc((size_t)m->sk->count, sizeof(float));
    if (!kv) {
        free(key_used);
        free(p);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    rep->first = 1 << 30;
    rep->last = -(1 << 30);
    for (int r = 0; r < f->count; r++) {
        if (!f->has[r] && !f->reference[r]) {
            rep->missing++;
            continue;
        }
        float frame = (float)(by_time ? (int)floor(f->seconds[r] * use_fps + 0.5) : f->frame[r]) + 1.0f;
        for (int k = 0; k < m->sk->count; k++) kv[k] = 0.0f;
        for (int i = 0; i < p->map_count; i++) {
            int k = key_of_entry[i];
            if (k < 0) continue;
            const MrtMapEntry* e = &p->map[i];
            float v = f->value[r][e->src] * (p->face_gain > 0.0f ? p->face_gain : 1.0f);
            kv[k] += mrt_entry_eval(e, v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v);
        }
        for (int k = 1; k < m->sk->count; k++) {
            if (!key_used[k]) continue;
            char path[TL_CURVE_PROP_LEN];
            shapekey_value_path(m->sk->keys[k].name, path, (int)sizeof path);
            shapekey_set_value(m, k, kv[k]);
            if (anim_key_prop(s, object, "", path, kv[k], frame, 0) > 0) rep->keys++;
        }
        rep->frames++;
        if ((int)frame < rep->first) rep->first = (int)frame;
        if ((int)frame > rep->last) rep->last = (int)frame;
    }
    free(kv);
    free(key_used);
    free(p);
    if (!rep->frames) rep->first = rep->last = 0;
    return true;
}
