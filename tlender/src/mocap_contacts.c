// The contact tracks of the Mocap tab (mocap_contacts.h, plan RG4): RGB MoCap's foot-lock files read and written as its
// window does (mocap/foot_contacts.py, footlock_editor.py, preview_data.load_contact_track).
#include "mocap_contacts.h"
#include "i18n.h"
#include "io_json.h"
#include "io_npy.h"
#include "platform.h"
#include "platform_files.h"
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mct_init(MocapContacts* c) {
    memset(c, 0, sizeof *c);
    c->sel_track = c->sel_index = -1;
}

static void track_clear(McTrack* t) { t->n = 0; }

static bool track_push(McTrack* t, McRange r) {
    if (t->n >= t->cap) {
        int cap = t->cap ? t->cap * 2 : 16;
        McRange* n = realloc(t->r, (size_t)cap * sizeof *n);
        if (!n) return false;
        t->r = n, t->cap = cap;
    }
    t->r[t->n++] = r;
    return true;
}

static bool track_insert(McTrack* t, int at, McRange r) {
    if (!track_push(t, r)) return false;
    memmove(t->r + at + 1, t->r + at, (size_t)(t->n - 1 - at) * sizeof *t->r);
    t->r[at] = r;
    return true;
}

static void track_remove(McTrack* t, int at) {
    memmove(t->r + at, t->r + at + 1, (size_t)(t->n - 1 - at) * sizeof *t->r);
    t->n--;
}

static void track_copy(McTrack* dst, const McTrack* src) {
    track_clear(dst);
    for (int i = 0; i < src->n; i++) track_push(dst, src->r[i]);
}

void mct_free(MocapContacts* c) {
    for (int t = 0; t < MCT_TRACKS; t++) free(c->ranges[t].r), free(c->automatic[t].r);
    free(c->sources);
    mct_init(c);
}

const char* mct_base_of(const char* kind, char* out, size_t cap) {
    out[0] = 0;
    if (kind && !strncmp(kind, "corrected_", 10) && kind[10]) snprintf(out, cap, "%s", kind + 10);
    return out;
}

static int cmp_range(const void* a, const void* b) {
    const McRange *x = a, *y = b;
    return x->start != y->start ? (x->start < y->start ? -1 : 1) : (x->end < y->end ? -1 : x->end > y->end);
}

bool mct_normalize(McTrack* t, int frames) {
    qsort(t->r, (size_t)t->n, sizeof *t->r, cmp_range);
    int o = 0;
    for (int i = 0; i < t->n; i++) {
        McRange r = t->r[i];
        if (!(0 <= r.start && r.start < r.end && r.end <= frames)) return false;
        if (o && r.start < t->r[o - 1].end) {
            if (r.end > t->r[o - 1].end) t->r[o - 1].end = r.end;
        } else
            t->r[o++] = r;
    }
    t->n = o;
    return true;
}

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

static bool exists(const char* p) {
    uint64_t sz;
    int64_t mt;
    bool dir;
    return tl_file_stat(p, &sz, &mt, &dir) && !dir;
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

// Whether two "sources" objects (name -> [size, mtime_ns]) are the same
static bool same_sources(const JsonValue* a, const JsonValue* b) {
    if (!a || !b || a->type != JSON_OBJECT || b->type != JSON_OBJECT || a->count != b->count) return false;
    for (uint32_t i = 0; i < a->count; i++) {
        const JsonValue* o = json_get(b, a->members[i].key);
        const JsonValue* v = &a->members[i].value;
        if (!o || json_len(o) != json_len(v)) return false;
        for (size_t k = 0; k < json_len(v); k++)
            if (json_num(json_at(v, k), -1) != json_num(json_at(o, k), -2)) return false;
    }
    return true;
}

// The sources still are the files on disk (size, and the time to the second: the stamp is in nanoseconds)
static bool sources_current(const char* project, const JsonValue* src) {
    for (uint32_t i = 0; src && i < src->count; i++) {
        char p[1300];
        snprintf(p, sizeof p, "%s/%s", project, src->members[i].key);
        uint64_t sz;
        int64_t mt;
        bool dir;
        if (!tl_file_stat(p, &sz, &mt, &dir) || dir) return false;
        const JsonValue* st = &src->members[i].value;
        if ((double)sz != json_num(json_at(st, 0), -1)) return false;
        double ns = json_num(json_at(st, 1), 0);
        if (fabs(ns / 1e9 - (double)mt) > 2.5) return false;
    }
    return true;
}

static bool read_pairs(const JsonValue* arr, McTrack* t) {
    for (size_t i = 0; i < json_len(arr); i++) {
        const JsonValue* p = json_at(arr, i);
        if (json_len(p) != 2) return false;
        track_push(t, (McRange){ json_int(json_at(p, 0), -1), json_int(json_at(p, 1), -1) });
    }
    return true;
}

bool mct_load(MocapContacts* c, const char* project, const char* kind, char* err, size_t cap) {
    mct_free(c);
    if (cap) err[0] = 0;
    char base[48];
    mct_base_of(kind, base, sizeof base);
    if (!base[0]) return false; // the uncorrected result has no contacts
    snprintf(c->project, sizeof c->project, "%s", project);
    snprintf(c->base, sizeof c->base, "%s", base);
    char p[1300], report_p[1300], archive_p[1300], sources_p[1300];
    snprintf(p, sizeof p, "%s/corrected_%s_correct_pending.json", project, base);
    if (exists(p)) return false; // a correction not finished: no tracks (its window waits for it too)
    snprintf(report_p, sizeof report_p, "%s/corrected_%s_correction.json", project, base);
    snprintf(archive_p, sizeof archive_p, "%s/corrected_%s_contacts.npz", project, base);
    snprintf(sources_p, sizeof sources_p, "%s/corrected_%s_sources.json", project, base);
    if (!exists(report_p) || !exists(archive_p) || !exists(sources_p)) return false;
    size_t sl;
    c->sources = read_text(sources_p, &sl);
    JsonDoc sources = { 0 }, report = { 0 };
    bool ok = false;
    TlNpz z = { 0 };
    char jerr[128];
    if (!c->sources || !json_parse(c->sources, sl, &sources, jerr, sizeof jerr) || sources.root.type != JSON_OBJECT) {
        snprintf(err, cap, TR("Não deu para ler %s."), sources_p);
        goto done;
    }
    // trim the raw text (it goes inside the state as it is)
    {
        char* s = c->sources;
        size_t a = 0, b = strlen(s);
        while (a < b && (s[a] == ' ' || s[a] == '\n' || s[a] == '\r' || s[a] == '\t' || (unsigned char)s[a] == 0xEF ||
                         (unsigned char)s[a] == 0xBB || (unsigned char)s[a] == 0xBF))
            a++;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\n' || s[b - 1] == '\r' || s[b - 1] == '\t')) b--;
        memmove(s, s + a, b - a);
        s[b - a] = 0;
    }
    if (!sources_current(project, &sources.root)) goto done; // the motion changed since: no tracks
    if (!load_json(report_p, &report)) {
        snprintf(err, cap, TR("Não deu para ler %s."), report_p);
        goto done;
    }
    c->frames = json_get_int(&report.root, "frames", 0);
    c->fps = json_get_num(&report.root, "fps", 0);
    snprintf(c->mode, sizeof c->mode, "%s", json_get_str(&report.root, "mode", "flat"));
    if (c->frames < 1 || !(c->fps > 0)) {
        snprintf(err, cap, "%s", TR("O relatório da correção não tem quadros/fps."));
        goto done;
    }
    if (!npz_read_file(archive_p, &z, err, cap)) goto done;
    const TlNpy* seg = npz_get(&z, "segments");
    const TlNpy* aut = npz_get(&z, "automatic");
    bool seg_empty = false;
    for (int i = 0; i < z.count; i++)
        if (!strcmp(z.names[i], "segments") && z.arrays[i].ndim == 2 && z.arrays[i].shape[0] == 0) seg_empty = true;
    if ((!seg && !seg_empty) || (seg && (seg->ndim != 2 || seg->shape[1] != 6))) {
        snprintf(err, cap, "%s", TR("Contatos inválidos (segments)."));
        goto done;
    }
    McTrack generated[MCT_TRACKS] = { 0 };
    for (long long i = 0; seg && i < seg->shape[0]; i++) {
        int foot = (int)seg->data[i * 6];
        if (foot == 0 || foot == 1) track_push(&generated[foot], (McRange){ (int)seg->data[i * 6 + 1], (int)seg->data[i * 6 + 2] });
    }
    for (int f = 0; f < 2; f++) {
        if (aut && aut->ndim == 2 && aut->shape[1] == 3) {
            for (long long i = 0; i < aut->shape[0]; i++)
                if ((int)aut->data[i * 3] == f) track_push(&c->automatic[f], (McRange){ (int)aut->data[i * 3 + 1], (int)aut->data[i * 3 + 2] });
        } else
            track_copy(&c->automatic[f], &generated[f]);
    }
    // the hands: the correction report's hand_lock
    const JsonValue* hand = json_get(&report.root, "hand_lock");
    const JsonValue* hseg = json_get(hand, "segments");
    for (size_t i = 0; i < json_len(hseg); i++) {
        const JsonValue* s = json_at(hseg, i);
        int h = json_get_int(s, "foot", -1);
        if (h == 0 || h == 1) track_push(&generated[2 + h], (McRange){ json_get_int(s, "start", 0), json_get_int(s, "end", 0) });
    }
    const JsonValue* hauto = json_get(hand, "automatic");
    for (int h = 0; h < 2; h++) read_pairs(json_at(hauto, (size_t)h), &c->automatic[2 + h]);
    bool valid = true;
    for (int t = 0; t < MCT_TRACKS; t++) valid = valid && mct_normalize(&generated[t], c->frames) && mct_normalize(&c->automatic[t], c->frames);
    if (!valid) {
        snprintf(err, cap, "%s", TR("Os intervalos dos contatos saem do movimento."));
        for (int t = 0; t < MCT_TRACKS; t++) free(generated[t].r);
        goto done;
    }
    // the edits (foot_contacts.read_edit)
    JsonDoc state = { 0 }, edit = { 0 };
    char state_p[1300];
    snprintf(state_p, sizeof state_p, "%s/footlock_%s_state.json", project, base);
    bool edited = false;
    McTrack edits[MCT_TRACKS] = { 0 };
    int edit_tracks = 0;
    if (exists(state_p) && load_json(state_p, &state)) {
        snprintf(c->revision, sizeof c->revision, "%s", json_get_str(&state.root, "revision", ""));
        if (json_get_bool(&state.root, "manual", false)) {
            if (json_get_int(&state.root, "frames", -1) != c->frames || json_get_num(&state.root, "fps", -1) != c->fps ||
                !same_sources(json_get(&state.root, "sources"), &sources.root)) {
                snprintf(c->warning, sizeof c->warning, "%s",
                         TR("As edições dos contatos salvas são de um movimento antigo: valem os contatos automáticos. Revise as trilhas."));
            } else {
                const char* file = json_get_str(&state.root, "file", "");
                char e0[96], e1[96], ep[1300];
                snprintf(e0, sizeof e0, "footlock_%s_edit0.json", base);
                snprintf(e1, sizeof e1, "footlock_%s_edit1.json", base);
                snprintf(ep, sizeof ep, "%s/%s", project, file);
                if ((strcmp(file, e0) && strcmp(file, e1)) || !load_json(ep, &edit) ||
                    strcmp(json_get_str(&edit.root, "revision", ""), c->revision)) {
                    snprintf(c->warning, sizeof c->warning, "%s", TR("Gravação dos contatos incompleta: edite as trilhas de novo."));
                } else {
                    const JsonValue* rs = json_get(&edit.root, "ranges");
                    edit_tracks = (int)json_len(rs);
                    bool good = edit_tracks == 2 || edit_tracks == 4;
                    for (int t = 0; good && t < edit_tracks; t++)
                        good = read_pairs(json_at(rs, (size_t)t), &edits[t]) && mct_normalize(&edits[t], c->frames);
                    if (good) edited = true;
                    else
                        snprintf(c->warning, sizeof c->warning, "%s", TR("Gravação dos contatos inválida: edite as trilhas de novo."));
                }
            }
        }
    }
    for (int t = 0; t < MCT_TRACKS; t++) {
        const McTrack* from = edited && (t < edit_tracks) ? &edits[t] : edited ? &generated[t] : c->revision[0] ? &c->automatic[t] : &generated[t];
        track_copy(&c->ranges[t], from);
        free(generated[t].r), free(edits[t].r);
    }
    c->manual = edited;
    json_free(&state);
    json_free(&edit);
    c->available = ok = true;
done:
    json_free(&sources);
    json_free(&report);
    npz_free(&z);
    if (!ok) {
        char keep[300];
        snprintf(keep, sizeof keep, "%s", err);
        mct_free(c);
        snprintf(err, cap, "%s", keep);
    }
    return ok;
}

int mct_insertion(const MocapContacts* c, int track, int frame) {
    const McTrack* t = &c->ranges[track];
    int lo = 0, hi = t->n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (t->r[mid].start <= frame) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int mct_find(const MocapContacts* c, int track, int frame) {
    if (track < 0 || track >= MCT_TRACKS) return -1;
    int i = mct_insertion(c, track, frame) - 1;
    return i >= 0 && c->ranges[track].r[i].start <= frame && frame < c->ranges[track].r[i].end ? i : -1;
}

bool mct_active(const MocapContacts* c, int track, int frame) { return c->available && mct_find(c, track, frame) >= 0; }

void mct_limits(const MocapContacts* c, int track, int index, bool existing, int* low, int* high) {
    const McTrack* t = &c->ranges[track];
    *low = index > 0 ? t->r[index - 1].end : 0;
    int nx = index + (existing ? 1 : 0);
    *high = nx < t->n ? t->r[nx].start : c->frames;
}

static void command(MocapContacts* c, const McCommand* k) {
    McTrack* t = &c->ranges[k->track];
    if (!k->had) track_insert(t, k->index, k->after);
    else if (!k->has) track_remove(t, k->index);
    else t->r[k->index] = k->after;
    c->sel_track = k->has ? k->track : -1;
    c->sel_index = k->has ? k->index : -1;
}

bool mct_change(MocapContacts* c, int track, int index, const McRange* before, const McRange* after) {
    if (!c->available || track < 0 || track >= MCT_TRACKS || (!before && !after)) return false;
    McCommand k = { track, index, before != NULL, after != NULL, before ? *before : (McRange){ 0, 0 }, after ? *after : (McRange){ 0, 0 } };
    if (k.had && k.has && k.before.start == k.after.start && k.before.end == k.after.end) return false;
    command(c, &k);
    if (c->nundo == MCT_UNDO) memmove(c->undo, c->undo + 1, (MCT_UNDO - 1) * sizeof *c->undo), c->nundo--;
    c->undo[c->nundo++] = k;
    c->nredo = 0;
    return true;
}

bool mct_add(MocapContacts* c, int track, int frame) {
    if (!c->available || track < 0 || track >= MCT_TRACKS) return false;
    if (frame < 0) frame = 0;
    if (frame > c->frames - 1) frame = c->frames - 1;
    int index = mct_insertion(c, track, frame);
    const McTrack* t = &c->ranges[track];
    if (index && t->r[index - 1].end > frame) return false;
    int high = index < t->n ? t->r[index].start : c->frames;
    int len = (int)floor(c->fps * 0.3 + 0.5); // Python's round() of fps*.3 (no halves at the usual rates)
    if (len < 1) len = 1;
    int end = frame + len < high ? frame + len : high;
    if (end <= frame) return false;
    McRange r = { frame, end };
    return mct_change(c, track, index, NULL, &r);
}

bool mct_delete_selected(MocapContacts* c) {
    if (!c->available || c->sel_track < 0 || c->sel_index < 0 || c->sel_index >= c->ranges[c->sel_track].n) return false;
    McRange r = c->ranges[c->sel_track].r[c->sel_index];
    return mct_change(c, c->sel_track, c->sel_index, &r, NULL);
}

bool mct_undo(MocapContacts* c) {
    if (!c->available || !c->nundo) return false;
    McCommand k = c->undo[--c->nundo];
    c->redo[c->nredo++] = k;
    McCommand inv = { k.track, k.index, k.has, k.had, k.after, k.before };
    command(c, &inv);
    return true;
}

bool mct_redo(MocapContacts* c) {
    if (!c->available || !c->nredo) return false;
    McCommand k = c->redo[--c->nredo];
    c->undo[c->nundo++] = k;
    command(c, &k);
    return true;
}

void mct_reset_track(MocapContacts* c, int track) {
    if (!c->available || track < 0 || track >= MCT_TRACKS) return;
    track_copy(&c->ranges[track], &c->automatic[track]);
    c->nundo = c->nredo = 0;
    c->sel_track = c->sel_index = -1;
}

// --- Saving (foot_contacts.save_edit + storage.atomic_json) ---------------------------------------------------------------
static void new_revision(char out[33]) {
    static uint64_t s;
    if (!s) s = (uint64_t)(tl_time_seconds() * 1e9) ^ (uint64_t)(uintptr_t)&s ^ 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < 32; i += 16) {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        snprintf(out + i, 17, "%016llx", (unsigned long long)s);
    }
    out[12] = '4'; // a uuid4's hex
    out[32] = 0;
}

static bool write_atomic(const char* path, const char* text) {
    char tmp[1400];
    char rev[33];
    new_revision(rev);
    snprintf(tmp, sizeof tmp, "%s.%s.tmp", path, rev);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) tl_remove_file(tmp);
    return ok;
}

// Python's float repr for the usual rates (30.0, 29.97...)
static void py_float(double v, char* out, size_t cap) {
    snprintf(out, cap, "%.17g", v);
    for (int d = 1; d <= 17; d++) {
        char t[64];
        snprintf(t, sizeof t, "%.*f", d, v);
        if (atof(t) == v) {
            snprintf(out, cap, "%s", t);
            break;
        }
    }
}

typedef struct Buf {
    char* s;
    size_t n, cap;
} Buf;

static void bput(Buf* b, const char* fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int w = vsnprintf(b->s ? b->s + b->n : NULL, b->s ? b->cap - b->n : 0, fmt, ap);
        va_end(ap);
        if (w < 0) return;
        if (b->s && b->n + (size_t)w < b->cap) {
            b->n += (size_t)w;
            return;
        }
        size_t cap = (b->cap + (size_t)w + 256) * 2;
        char* s = realloc(b->s, cap);
        if (!s) return;
        b->s = s, b->cap = cap;
    }
}

// The sources object re-indented under a key of the state (json.dumps(indent=2) nests it two spaces deeper)
static void put_nested(Buf* b, const char* raw) {
    for (const char* p = raw; *p; p++) {
        if (*p == '\r') continue;
        bput(b, "%c", *p);
        if (*p == '\n') bput(b, "  ");
    }
}

bool mct_save(MocapContacts* c, bool manual, char* err, size_t cap) {
    if (cap) err[0] = 0;
    if (!c->available) {
        snprintf(err, cap, "%s", TR("Não há contatos para gravar."));
        return false;
    }
    if (c->frames < 1 || !(c->fps > 0)) {
        snprintf(err, cap, "%s", TR("Base de tempo dos contatos inválida."));
        return false;
    }
    if (!manual)
        for (int t = 0; t < MCT_TRACKS; t++) track_copy(&c->ranges[t], &c->automatic[t]);
    for (int t = 0; t < MCT_TRACKS; t++)
        if (!mct_normalize(&c->ranges[t], c->frames)) {
            snprintf(err, cap, "%s", TR("Os intervalos dos contatos saem do movimento."));
            return false;
        }
    char state_p[1300], prev_file[128] = "", fps[48];
    snprintf(state_p, sizeof state_p, "%s/footlock_%s_state.json", c->project, c->base);
    JsonDoc prev = { 0 };
    if (exists(state_p) && load_json(state_p, &prev)) {
        snprintf(prev_file, sizeof prev_file, "%s", json_get_str(&prev.root, "file", ""));
        json_free(&prev);
    }
    char rev[33];
    new_revision(rev);
    py_float(c->fps, fps, sizeof fps);
    char file[128] = "";
    if (manual) {
        size_t l = strlen(prev_file);
        bool was1 = l >= 10 && !strcmp(prev_file + l - 10, "edit1.json");
        snprintf(file, sizeof file, "footlock_%s_edit%d.json", c->base, was1 ? 0 : 1);
        Buf e = { 0 };
        bput(&e, "{\n  \"revision\": \"%s\",\n  \"ranges\": [", rev);
        for (int t = 0; t < MCT_TRACKS; t++) {
            const McTrack* tr = &c->ranges[t];
            bput(&e, "%s\n    [", t ? "," : "");
            for (int i = 0; i < tr->n; i++) bput(&e, "%s\n      [\n        %d,\n        %d\n      ]", i ? "," : "", tr->r[i].start, tr->r[i].end);
            bput(&e, tr->n ? "\n    ]" : "]");
        }
        bput(&e, "\n  ]\n}");
        char p[1300];
        snprintf(p, sizeof p, "%s/%s", c->project, file);
        bool ok = e.s && write_atomic(p, e.s);
        free(e.s);
        if (!ok) {
            snprintf(err, cap, TR("Não deu para gravar %s."), p);
            return false;
        }
        c->saves++;
    }
    Buf s = { 0 };
    bput(&s, "{\n  \"frames\": %d,\n  \"fps\": %s,\n  \"sources\": ", c->frames, fps);
    put_nested(&s, c->sources ? c->sources : "{}");
    bput(&s, ",\n  \"revision\": \"%s\",\n  \"manual\": %s", rev, manual ? "true" : "false");
    if (manual) bput(&s, ",\n  \"file\": \"%s\"", file);
    bput(&s, "\n}");
    bool ok = s.s && write_atomic(state_p, s.s);
    free(s.s);
    if (!ok) {
        snprintf(err, cap, TR("Não deu para gravar %s."), state_p);
        return false;
    }
    c->saves++;
    snprintf(c->revision, sizeof c->revision, "%s", rev);
    c->manual = manual;
    c->warning[0] = 0;
    if (!manual) c->nundo = c->nredo = 0, c->sel_track = c->sel_index = -1;
    return true;
}
