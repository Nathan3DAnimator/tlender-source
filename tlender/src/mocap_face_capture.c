// The face of the Mocap tab (mocap_face_capture.h, plan RG4): RGB MoCap's face_capture.npz, neutral face and One Euro
// smoothing, as rows the face importer keys onto shape keys.
#include "mocap_face_capture.h"
#include "face_rig.h"
#include "i18n.h"
#include "io_json.h"
#include "io_npy.h"
#include "platform.h"
#include "platform_files.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const k_channels[MFC_CHANNELS] = {
    "browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
    "cheekSquintRight", "eyeBlinkLeft", "eyeBlinkRight", "eyeLookDownLeft", "eyeLookDownRight", "eyeLookInLeft", "eyeLookInRight",
    "eyeLookOutLeft", "eyeLookOutRight", "eyeLookUpLeft", "eyeLookUpRight", "eyeSquintLeft", "eyeSquintRight", "eyeWideLeft",
    "eyeWideRight", "jawForward", "jawLeft", "jawOpen", "jawRight", "mouthClose", "mouthDimpleLeft", "mouthDimpleRight",
    "mouthFrownLeft", "mouthFrownRight", "mouthFunnel", "mouthLeft", "mouthLowerDownLeft", "mouthLowerDownRight", "mouthPressLeft",
    "mouthPressRight", "mouthPucker", "mouthRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper",
    "mouthSmileLeft", "mouthSmileRight", "mouthStretchLeft", "mouthStretchRight", "mouthUpperUpLeft", "mouthUpperUpRight",
    "noseSneerLeft", "noseSneerRight", "tongueOut",
};

const char* mfc_channel_name(int c) { return c >= 0 && c < MFC_CHANNELS ? k_channels[c] : ""; }

static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) free(b), b = NULL;
    fclose(f);
    if (b) b[n] = 0, *len = (size_t)n;
    return b;
}

static bool load_json(const char* path, JsonDoc* d) {
    size_t n;
    char* t = read_text(path, &n);
    if (!t) return false;
    char e[128];
    bool ok = json_parse(t, n, d, e, sizeof e);
    free(t);
    return ok;
}

static bool exists(const char* p) {
    uint64_t sz;
    int64_t mt;
    bool dir;
    return tl_file_stat(p, &sz, &mt, &dir) && !dir;
}

// people_store.root_for: the group above a person's project, else the project itself
bool mfc_root_for(const char* project, char* root, size_t cap, char* err, size_t ecap) {
    char p[1300];
    snprintf(p, sizeof p, "%s/project.json", project);
    JsonDoc d;
    if (!load_json(p, &d)) {
        snprintf(err, ecap, TR("Não deu para ler %s."), p);
        return false;
    }
    const char* rel = json_get_str(&d.root, "people_root", NULL);
    if (!rel) snprintf(root, cap, "%s", project);
    else snprintf(root, cap, "%s/%s", project, rel);
    json_free(&d);
    return true;
}

int mfc_project_person(const char* project) {
    char p[1300];
    snprintf(p, sizeof p, "%s/project.json", project);
    JsonDoc d;
    if (!load_json(p, &d)) return 1;
    int id = json_get_int(&d.root, "person_id", 1);
    json_free(&d);
    return id;
}

bool mfc_project_time(const char* project, double* start, double* fps) {
    char p[1300];
    snprintf(p, sizeof p, "%s/project.json", project);
    JsonDoc d;
    *start = 0, *fps = 30;
    if (!load_json(p, &d)) return false;
    *start = json_get_num(&d.root, "start", 0);
    *fps = json_get_num(&d.root, "fps", 30);
    json_free(&d);
    return true;
}

void mfc_free(MocapFaceCapture* fc) {
    free(fc->identity), free(fc->ids), free(fc->valid), free(fc->values);
    memset(fc, 0, sizeof *fc);
}

bool mfc_load(const char* root, MocapFaceCapture* fc, char* err, size_t cap) {
    memset(fc, 0, sizeof *fc);
    if (cap) err[0] = 0;
    snprintf(fc->root, sizeof fc->root, "%s", root);
    char p[1300];
    snprintf(p, sizeof p, "%s/face_capture.npz", root);
    if (!exists(p)) return false;
    char pj[1300];
    snprintf(pj, sizeof pj, "%s/project.json", root);
    JsonDoc info;
    if (!load_json(pj, &info)) {
        snprintf(err, cap, TR("Não deu para ler %s."), pj);
        return false;
    }
    fc->fps = json_get_num(&info.root, "fps", 30);
    fc->start = json_get_num(&info.root, "start", 0);
    int frames = json_get_int(&info.root, "frames", 0);
    json_free(&info);
    int n = 0;
    fc->identity = npz_read_unicode(p, "identity", &n, err, cap);
    if (!fc->identity) return false;
    int nch = 0;
    char* names = npz_read_unicode(p, "channels", &nch, err, cap);
    if (!names) {
        mfc_free(fc);
        return false;
    }
    bool same = nch == MFC_CHANNELS;
    char* at = names;
    for (int c = 0; same && c < MFC_CHANNELS; c++) {
        char* nl = strchr(at, '\n');
        size_t l = nl ? (size_t)(nl - at) : strlen(at);
        same = l == strlen(k_channels[c]) && !strncmp(at, k_channels[c], l);
        at = nl ? nl + 1 : at + l;
    }
    free(names);
    TlNpz z;
    if (!same) {
        snprintf(err, cap, "%s", TR("Os canais do rosto não são os 52 do ARKit do RGB MoCap."));
        mfc_free(fc);
        return false;
    }
    if (!npz_read_file(p, &z, err, cap)) {
        mfc_free(fc);
        return false;
    }
    const TlNpy* ids = npz_get(&z, "ids");
    const TlNpy* valid = npz_get(&z, "valid");
    const TlNpy* values = npz_get(&z, "values");
    if (!ids || !valid || !values || ids->ndim != 1 || valid->ndim != 2 || values->ndim != 3 || valid->shape[0] != ids->shape[0] ||
        values->shape[0] != ids->shape[0] || values->shape[1] != valid->shape[1] || values->shape[2] != MFC_CHANNELS ||
        (frames > 0 && valid->shape[1] != frames)) {
        snprintf(err, cap, "%s", TR("Dados do rosto inválidos. Rode Rastrear rosto de novo."));
        npz_free(&z);
        mfc_free(fc);
        snprintf(fc->root, sizeof fc->root, "%s", root);
        return false;
    }
    fc->people = (int)ids->shape[0];
    fc->frames = (int)valid->shape[1];
    fc->ids = malloc((size_t)(fc->people ? fc->people : 1) * sizeof *fc->ids);
    fc->valid = malloc(valid->count ? valid->count : 1);
    fc->values = malloc((values->count ? values->count : 1) * sizeof(float));
    if (!fc->ids || !fc->valid || !fc->values) {
        npz_free(&z);
        mfc_free(fc);
        return false;
    }
    for (int i = 0; i < fc->people; i++) fc->ids[i] = (int)ids->data[i];
    for (size_t i = 0; i < valid->count; i++) fc->valid[i] = valid->data[i] != 0.0f;
    memcpy(fc->values, values->data, values->count * sizeof(float));
    for (int c = 0; c < MFC_CHANNELS; c++) fc->arkit[c] = face_arkit_find(k_channels[c]);
    npz_free(&z);
    return true;
}

int mfc_slot(const MocapFaceCapture* fc, int person) {
    for (int i = 0; i < fc->people; i++)
        if (fc->ids[i] == person) return i;
    return -1;
}

int mfc_resolve(const MocapFaceCapture* fc, int slot, double project_start, double project_fps, int frame, int* sample) {
    *sample = -1;
    double now = project_start + frame / (project_fps > 0 ? project_fps : 30.0);
    int index = (int)rint((now - fc->start) * fc->fps); // Python's round(): halves to even
    if (slot < 0 || slot >= fc->people || index < 0 || index >= fc->frames) return index;
    const unsigned char* v = fc->valid + (size_t)slot * (size_t)fc->frames;
    for (int k = index; k >= 0; k--)
        if (v[k]) {
            *sample = k;
            break;
        }
    return index;
}

// --- The neutral face (face_neutral.py) ----------------------------------------------------------------------------------
int mfc_neutral_frame(const MocapFaceCapture* fc, int person) {
    char p[1300];
    snprintf(p, sizeof p, "%s/face_neutral.json", fc->root);
    JsonDoc d;
    if (!fc->identity || !load_json(p, &d)) return -1;
    int frame = -1;
    if (json_get_int(&d.root, "version", 0) == 1 && !strcmp(json_get_str(&d.root, "identity", ""), fc->identity)) {
        char key[24];
        snprintf(key, sizeof key, "%d", person);
        const JsonValue* row = json_get(json_get(&d.root, "people"), key);
        const JsonValue* f = json_get(row, "frame");
        int slot = mfc_slot(fc, person);
        if (f && f->type == JSON_NUMBER && f->num == floor(f->num) && slot >= 0 && f->num >= 0 && f->num < fc->frames &&
            fc->valid[(size_t)slot * (size_t)fc->frames + (size_t)f->num])
            frame = (int)f->num;
    }
    json_free(&d);
    return frame;
}

static void json_quote(const char* s, char* out, size_t cap) {
    size_t o = 0;
    if (cap < 3) return;
    out[o++] = '"';
    for (; *s && o + 8 < cap; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') out[o++] = '\\', out[o++] = (char)ch;
        else if (ch == '\n') out[o++] = '\\', out[o++] = 'n';
        else if (ch < 0x20) o += (size_t)snprintf(out + o, cap - o, "\\u%04x", ch);
        else out[o++] = (char)ch;
    }
    out[o++] = '"';
    out[o] = 0;
}

static bool write_atomic(const char* path, const char* text) {
    char tmp[1400];
    snprintf(tmp, sizeof tmp, "%s.%lld.tmp", path, (long long)(tl_time_seconds() * 1e6));
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) tl_remove_file(tmp);
    return ok;
}

// Rewrites face_neutral.json with the people of `keep` (when its identity matches) and `person` = frame (-1: removed)
static bool write_neutral(const char* root, const char* identity, int person, int frame, char* err, size_t cap) {
    char p[1300];
    snprintf(p, sizeof p, "%s/face_neutral.json", root);
    JsonDoc d = { 0 };
    bool have = load_json(p, &d);
    if (have && (json_get_int(&d.root, "version", 0) != 1 || (json_get(&d.root, "people") && json_get(&d.root, "people")->type != JSON_OBJECT))) {
        json_free(&d);
        snprintf(err, cap, "%s", TR("Ajustes do rosto neutro inválidos."));
        return false;
    }
    const char* old_id = have ? json_get_str(&d.root, "identity", NULL) : NULL;
    bool same = identity && old_id && !strcmp(identity, old_id);
    const char* id = identity ? identity : old_id;
    size_t idl = id ? strlen(id) * 2 + 16 : 16;
    char* q = malloc(idl);
    char* text = malloc(idl + 4096);
    if (!q || !text) {
        free(q), free(text), json_free(&d);
        return false;
    }
    if (id) json_quote(id, q, idl);
    else snprintf(q, idl, "null");
    size_t o = (size_t)snprintf(text, idl + 4096, "{\n  \"version\": 1,\n  \"identity\": %s,\n  \"people\": {", q);
    int written = 0;
    const JsonValue* people = have && (same || !identity) ? json_get(&d.root, "people") : NULL;
    char me[24];
    snprintf(me, sizeof me, "%d", person);
    for (uint32_t i = 0; people && i < people->count && o + 200 < idl + 4096; i++) {
        if (!strcmp(people->members[i].key, me)) continue;
        int f = json_get_int(&people->members[i].value, "frame", -1);
        char key[64];
        json_quote(people->members[i].key, key, sizeof key);
        o += (size_t)snprintf(text + o, idl + 4096 - o, "%s\n    %s: {\n      \"frame\": %d\n    }", written++ ? "," : "", key, f);
    }
    if (frame >= 0) o += (size_t)snprintf(text + o, idl + 4096 - o, "%s\n    \"%s\": {\n      \"frame\": %d\n    }", written++ ? "," : "", me, frame);
    snprintf(text + o, idl + 4096 - o, "%s}\n}", written ? "\n  " : "");
    json_free(&d);
    bool ok = write_atomic(p, text);
    free(q), free(text);
    if (!ok) snprintf(err, cap, TR("Não deu para gravar %s."), p);
    return ok;
}

bool mfc_set_neutral(const MocapFaceCapture* fc, int person, int frame, char* err, size_t cap) {
    int slot = mfc_slot(fc, person);
    if (slot < 0 || frame < 0 || frame >= fc->frames || !fc->valid[(size_t)slot * (size_t)fc->frames + (size_t)frame]) {
        snprintf(err, cap, "%s", TR("Escolha um quadro em que o rosto desta pessoa foi rastreado (não um mantido)."));
        return false;
    }
    return write_neutral(fc->root, fc->identity, person, frame, err, cap);
}

bool mfc_reset_neutral(const char* root, int person, char* err, size_t cap) {
    char p[1300];
    snprintf(p, sizeof p, "%s/face_neutral.json", root);
    if (!exists(p)) return true;
    return write_neutral(root, NULL, person, -1, err, cap);
}

// --- One Euro (face_smoothing.py + pear/temporal_filter.AdaptiveFilter) --------------------------------------------------
static void profile(const char* name, double* mn, double* beta, double* mx) {
    if (!strncmp(name, "eyeBlink", 8) || !strncmp(name, "eyeLook", 7)) *mn = 9.0, *beta = 3.2, *mx = 32.0;
    else if (!strncmp(name, "jaw", 3) || (!strncmp(name, "mouth", 5) && strncmp(name, "mouthSmile", 10) && strncmp(name, "mouthFrown", 10) &&
                                           strncmp(name, "mouthDimple", 11)))
        *mn = 4.5, *beta = 1.8, *mx = 24.0;
    else *mn = 2.4, *beta = 0.9, *mx = 16.0;
}

static double alpha(double cutoff, double dt) { return 1.0 / (1.0 + 1.0 / (2.0 * 3.14159265358979323846 * cutoff * dt)); }

void mfc_smooth(float* values, const unsigned char* valid, int frames, double fps) {
    if (!(fps > 0)) return;
    double mn[MFC_CHANNELS], beta[MFC_CHANNELS], mx[MFC_CHANNELS];
    for (int c = 0; c < MFC_CHANNELS; c++) profile(k_channels[c], &mn[c], &beta[c], &mx[c]);
    double raw[MFC_CHANNELS], val[MFC_CHANNELS], der[MFC_CHANNELS];
    bool seeded = false;
    int previous = -1;
    for (int f = 0; f < frames; f++) {
        if (!valid[f]) continue;
        float* x = values + (size_t)f * MFC_CHANNELS;
        double dt = previous < 0 ? 0.0 : (f - previous) / fps;
        previous = f;
        if (seeded && dt == 0.0) {
            for (int c = 0; c < MFC_CHANNELS; c++) x[c] = (float)val[c];
            continue;
        }
        if (!seeded || !(dt > 0.0 && dt <= 0.25)) {
            for (int c = 0; c < MFC_CHANNELS; c++) raw[c] = val[c] = x[c], der[c] = 0.0;
            seeded = true;
            continue; // the value stays the sample
        }
        double ad = alpha(1.0, dt);
        for (int c = 0; c < MFC_CHANNELS; c++) {
            double xc = x[c];
            der[c] += ad * ((xc - raw[c]) / dt - der[c]);
            double cut = mn[c] + beta[c] * fabs(der[c]);
            if (cut > mx[c]) cut = mx[c];
            val[c] += alpha(cut, dt) * (xc - val[c]);
            raw[c] = xc;
            x[c] = (float)val[c];
        }
    }
}

bool mfc_to_faceanim(const MocapFaceCapture* fc, const char* project, bool smooth, int first_frame, FaceAnim* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    char pj[1300];
    snprintf(pj, sizeof pj, "%s/project.json", project);
    JsonDoc st;
    if (!load_json(pj, &st)) {
        snprintf(err, cap, TR("Não deu para ler %s."), pj);
        return false;
    }
    double start = json_get_num(&st.root, "start", 0), fps = json_get_num(&st.root, "fps", 30);
    int frames = json_get_int(&st.root, "frames", 0);
    int person = json_get_int(&st.root, "person_id", 1);
    json_free(&st);
    int slot = mfc_slot(fc, person);
    if (slot < 0) {
        snprintf(err, cap, "%s", TR("Rode Rastrear rosto para esta pessoa primeiro."));
        return false;
    }
    if (frames < 1) {
        snprintf(err, cap, "%s", TR("O projeto não tem quadros."));
        return false;
    }
    size_t per = (size_t)fc->frames * MFC_CHANNELS;
    float* v = malloc(per * sizeof(float));
    if (!v) return false;
    memcpy(v, fc->values + (size_t)slot * per, per * sizeof(float));
    const unsigned char* valid = fc->valid + (size_t)slot * (size_t)fc->frames;
    if (smooth) mfc_smooth(v, valid, fc->frames, fc->fps);
    int neutral = mfc_neutral_frame(fc, person);
    if (neutral >= 0) {
        float base[MFC_CHANNELS];
        memcpy(base, v + (size_t)neutral * MFC_CHANNELS, sizeof base);
        for (size_t i = 0; i < per; i++) {
            float b = base[i % MFC_CHANNELS], d = 1.0f - b;
            float r = (v[i] - b) / (d > 0.1f ? d : 0.1f);
            v[i] = r < 0 ? 0 : r > 1 ? 1 : r;
        }
    }
    out->count = frames;
    out->fps = (float)fps;
    out->channels = FACEANIM_CHANNELS;
    out->frame = calloc((size_t)frames, sizeof *out->frame);
    out->seconds = calloc((size_t)frames, sizeof *out->seconds);
    out->value = calloc((size_t)frames, sizeof *out->value);
    out->has = calloc((size_t)frames, sizeof *out->has);
    out->reference = calloc((size_t)frames, sizeof *out->reference);
    if (!out->frame || !out->seconds || !out->value || !out->has || !out->reference) {
        free(v);
        faceanim_free(out);
        snprintf(err, cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    int tracked = 0;
    for (int i = 0; i < frames; i++) {
        int sample;
        mfc_resolve(fc, slot, start, fps, i, &sample);
        out->frame[i] = i + first_frame - 1;
        out->seconds[i] = (double)out->frame[i] / fps;
        if (sample < 0) continue;
        out->has[i] = true;
        tracked++;
        for (int c = 0; c < MFC_CHANNELS; c++)
            if (fc->arkit[c] >= 0 && fc->arkit[c] < FACEANIM_CHANNELS) out->value[i][fc->arkit[c]] = v[(size_t)sample * MFC_CHANNELS + (size_t)c];
    }
    free(v);
    if (!tracked) {
        faceanim_free(out);
        snprintf(err, cap, "%s", TR("Nenhum rosto foi rastreado nos quadros do movimento."));
        return false;
    }
    return true;
}
