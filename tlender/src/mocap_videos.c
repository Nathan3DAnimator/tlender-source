// Several videos on the Mocap tab (mocap_videos.h).
#include "mocap_videos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_json.h"
#include "mocap_engine_fit.h" // ms_fit_only (the Android build has no implicit declarations)
#include "mocap_people.h"
#include "mocap_session.h"
#include "platform.h"
#include "platform_files.h"

void mv_init(MvList* l) {
    memset(l, 0, sizeof *l);
    l->active = -1;
    l->next_id = 1;
}

void mv_file_name(const char* path, char* out, size_t cap) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    snprintf(out, cap, "%s", b);
}

static bool same_path(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = *a == '\\' ? '/' : *a, y = *b == '\\' ? '/' : *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return !*a && !*b;
}

int mv_add(MvList* l, const char* path, double duration, double fps, int width, int height) {
    for (int i = 0; i < l->count; i++)
        if (same_path(l->items[i].path, path)) return i;
    if (l->count >= MV_MAX) return -1;
    MvItem* it = &l->items[l->count];
    memset(it, 0, sizeof *it);
    it->id = l->next_id++;
    snprintf(it->path, sizeof it->path, "%s", path);
    it->duration = duration, it->fps = fps, it->width = width, it->height = height;
    it->role = MV_ROLE_PERSON;
    it->trim0 = 0, it->trim1 = (float)duration;
    if (l->active < 0) l->active = l->count;
    return l->count++;
}

int mv_find_id(const MvList* l, int id) {
    for (int i = 0; i < l->count; i++)
        if (l->items[i].id == id) return i;
    return -1;
}

int mv_reference(const MvList* l, int index) {
    if (index < 0 || index >= l->count) return -1;
    for (int hops = 0; hops < MV_MAX && l->items[index].role == MV_ROLE_ANGLE; hops++) {
        int r = mv_find_id(l, l->items[index].angle_of);
        if (r < 0 || r == index) break;
        index = r;
    }
    return index;
}

void mv_remove(MvList* l, int index) {
    if (index < 0 || index >= l->count) return;
    int id = l->items[index].id;
    // its angles: the first one becomes the reference of the others
    int heir = -1;
    for (int i = 0; i < l->count; i++)
        if (i != index && l->items[i].role == MV_ROLE_ANGLE && l->items[i].angle_of == id) {
            if (heir < 0) {
                heir = i;
                l->items[i].role = l->items[index].role;
                l->items[i].angle_of = l->items[index].angle_of;
                l->items[i].offset = 0, l->items[i].synced = false, l->items[i].offset_manual = false;
            } else {
                l->items[i].angle_of = l->items[heir].id;
                l->items[i].synced = l->items[i].offset_manual; // measured against the old reference
            }
        }
    memmove(&l->items[index], &l->items[index + 1], sizeof(MvItem) * (size_t)(l->count - index - 1));
    l->count--;
    if (l->active == index) l->active = l->count ? (index < l->count ? index : l->count - 1) : -1;
    else if (l->active > index) l->active--;
}

bool mv_set_role(MvList* l, int index, MvRole role, int of) {
    if (index < 0 || index >= l->count) return false;
    MvItem* it = &l->items[index];
    if (role == MV_ROLE_PERSON) {
        if (it->role != MV_ROLE_PERSON) it->offset = 0, it->synced = false, it->offset_manual = false;
        it->role = MV_ROLE_PERSON;
        it->angle_of = 0;
        return true;
    }
    int ref = mv_reference(l, of);
    if (ref < 0 || ref == index || of == index) return false;
    // its own angles go along to the new reference
    for (int i = 0; i < l->count; i++)
        if (i != index && l->items[i].role == MV_ROLE_ANGLE && l->items[i].angle_of == it->id) {
            l->items[i].angle_of = l->items[ref].id;
            l->items[i].synced = l->items[i].offset_manual = false;
        }
    if (it->role != MV_ROLE_ANGLE || it->angle_of != l->items[ref].id) it->synced = false, it->offset_manual = false, it->offset = 0;
    it->role = MV_ROLE_ANGLE;
    it->angle_of = l->items[ref].id;
    return true;
}

int mv_group(const MvList* l, int reference, int* out, int cap) {
    int n = 0;
    if (reference < 0 || reference >= l->count) return 0;
    if (n < cap) out[n++] = reference;
    for (int i = 0; i < l->count; i++)
        if (i != reference && mv_reference(l, i) == reference && n < cap) out[n++] = i;
    return n;
}

int mv_groups(const MvList* l, int* refs, int cap) {
    int n = 0;
    for (int i = 0; i < l->count; i++)
        if (mv_reference(l, i) == i && n < cap) refs[n++] = i;
    return n;
}

const char* mv_content_name(int content) {
    switch (content) {
    case MV_CONTENT_BODY: return N_("Só corpo");
    case MV_CONTENT_FACE: return N_("Só rosto");
    default: return N_("Corpo e rosto");
    }
}

bool mv_has_body(const MvList* l, int index) {
    return index >= 0 && index < l->count && l->items[index].content != MV_CONTENT_FACE;
}

bool mv_set_content(MvList* l, int index, MvContent content) {
    if (index < 0 || index >= l->count || content < 0 || content >= MV_CONTENT_COUNT) return false;
    MvItem* it = &l->items[index];
    if (it->content == (int)content) return false;
    it->content = content;
    if (content != MV_CONTENT_FACE) return true;
    // a face-only reference gives the group to its first angle that has the body
    int mem[MV_MAX], nm = mv_group(l, index, mem, MV_MAX);
    if (mv_reference(l, index) == index && nm > 1) {
        int heir = -1;
        for (int k = 1; k < nm && heir < 0; k++)
            if (mv_has_body(l, mem[k])) heir = mem[k];
        if (heir >= 0) {
            mv_set_role(l, heir, MV_ROLE_PERSON, -1);
            for (int k = 0; k < nm; k++)
                if (mem[k] != heir) mv_set_role(l, mem[k], MV_ROLE_ANGLE, heir);
        }
    } else if (nm == 1 && it->role == MV_ROLE_PERSON) {
        // alone: the face of the first video that has the body
        for (int j = 0; j < l->count; j++)
            if (j != index && mv_has_body(l, j)) {
                mv_set_role(l, index, MV_ROLE_ANGLE, j);
                break;
            }
    }
    return true;
}

int mv_face_source(const MvList* l, int index) {
    if (index < 0 || index >= l->count) return -1;
    int mem[MV_MAX], nm = mv_group(l, mv_reference(l, index), mem, MV_MAX);
    for (int k = 0; k < nm; k++)
        if (l->items[mem[k]].content == MV_CONTENT_FACE) return mem[k];
    for (int k = 0; k < nm; k++)
        if (l->items[mem[k]].content == MV_CONTENT_BOTH) return mem[k];
    return -1;
}

void mv_role_label(const MvList* l, int index, char* out, size_t cap) {
    if (index < 0 || index >= l->count) {
        out[0] = 0;
        return;
    }
    const MvItem* it = &l->items[index];
    int r = it->role == MV_ROLE_ANGLE ? mv_find_id(l, it->angle_of) : -1;
    if (r < 0) {
        snprintf(out, cap, "%s", TR("Pessoa nova"));
        return;
    }
    char name[256];
    mv_file_name(l->items[r].path, name, sizeof name);
    if (it->content == MV_CONTENT_FACE) snprintf(out, cap, TR("Rosto de: %s"), name); // the face's camera of that body
    else snprintf(out, cap, TR("Outro ângulo de: %s"), name);
}

// --- Saved ------------------------------------------------------------------------------------------------------------------
bool mv_save(const MvList* l, const char* path, char* err, size_t cap) {
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "version", 1);
    jw_kint(&w, "active", l->active);
    jw_kint(&w, "next_id", l->next_id);
    jw_key(&w, "videos");
    jw_arr_begin(&w);
    for (int i = 0; i < l->count; i++) {
        const MvItem* it = &l->items[i];
        jw_obj_begin(&w);
        jw_kint(&w, "id", it->id);
        jw_kstr(&w, "path", it->path);
        jw_kfloat(&w, "duration", it->duration);
        jw_kfloat(&w, "fps", it->fps);
        jw_kint(&w, "width", it->width);
        jw_kint(&w, "height", it->height);
        jw_kstr(&w, "role", it->role == MV_ROLE_ANGLE ? "angle" : "person");
        jw_kint(&w, "angle_of", it->angle_of);
        jw_kstr(&w, "content", it->content == MV_CONTENT_FACE ? "face" : it->content == MV_CONTENT_BODY ? "body" : "both");
        jw_kfloat(&w, "trim0", it->trim0);
        jw_kfloat(&w, "trim1", it->trim1);
        jw_kfloat(&w, "offset", it->offset);
        jw_kbool(&w, "offset_manual", it->offset_manual);
        jw_kbool(&w, "synced", it->synced);
        jw_kfloat(&w, "sync_conf", it->sync_conf);
        jw_kint(&w, "sync_method", it->sync_method);
        jw_kbool(&w, "people", it->people);
        jw_kstr(&w, "root", it->root);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && fwrite(w.buf, 1, w.len, f) == w.len;
    if (f) fclose(f);
    ok = ok && tl_replace_file(tmp, path);
    if (!ok) snprintf(err, cap, TR("Não deu para gravar %s."), path);
    jw_free(&w);
    return ok;
}

bool mv_load(MvList* l, const char* path, char* err, size_t cap) {
    mv_init(l);
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        snprintf(err, cap, TR("Não deu para abrir %s."), path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = n > 0 && n < (8l << 20) ? malloc((size_t)n + 1) : NULL;
    bool ok = text && fread(text, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    JsonDoc d;
    char jerr[128] = "";
    if (ok) text[n] = 0, ok = json_parse(text, (size_t)n, &d, jerr, sizeof jerr);
    free(text);
    if (!ok) {
        snprintf(err, cap, "%s: %s", path, jerr);
        return false;
    }
    const JsonValue* v = json_get(&d.root, "videos");
    for (size_t i = 0; i < json_len(v) && l->count < MV_MAX; i++) {
        const JsonValue* o = json_at(v, i);
        MvItem* it = &l->items[l->count++];
        memset(it, 0, sizeof *it);
        it->id = json_get_int(o, "id", 0);
        snprintf(it->path, sizeof it->path, "%s", json_get_str(o, "path", ""));
        it->duration = json_get_num(o, "duration", 0), it->fps = json_get_num(o, "fps", 30);
        it->width = json_get_int(o, "width", 0), it->height = json_get_int(o, "height", 0);
        it->role = !strcmp(json_get_str(o, "role", "person"), "angle") ? MV_ROLE_ANGLE : MV_ROLE_PERSON;
        it->angle_of = json_get_int(o, "angle_of", 0);
        const char* ct = json_get_str(o, "content", "both");
        it->content = !strcmp(ct, "face") ? MV_CONTENT_FACE : !strcmp(ct, "body") ? MV_CONTENT_BODY : MV_CONTENT_BOTH;
        it->trim0 = (float)json_get_num(o, "trim0", 0), it->trim1 = (float)json_get_num(o, "trim1", it->duration);
        it->offset = json_get_num(o, "offset", 0);
        it->offset_manual = json_get_bool(o, "offset_manual", false);
        it->synced = json_get_bool(o, "synced", false);
        it->sync_conf = (float)json_get_num(o, "sync_conf", 0);
        it->sync_method = json_get_int(o, "sync_method", 0);
        it->people = json_get_bool(o, "people", false);
        snprintf(it->root, sizeof it->root, "%s", json_get_str(o, "root", ""));
        if (!it->path[0] || it->id <= 0) l->count--;
    }
    l->next_id = json_get_int(&d.root, "next_id", 1);
    for (int i = 0; i < l->count; i++)
        if (l->items[i].id >= l->next_id) l->next_id = l->items[i].id + 1;
    l->active = json_get_int(&d.root, "active", 0);
    if (l->active >= l->count) l->active = l->count - 1;
    if (l->count && l->active < 0) l->active = 0;
    // a role pointing at a video no longer there: a new person
    for (int i = 0; i < l->count; i++)
        if (l->items[i].role == MV_ROLE_ANGLE && (mv_find_id(l, l->items[i].angle_of) < 0 || mv_reference(l, i) == i))
            l->items[i].role = MV_ROLE_PERSON, l->items[i].angle_of = 0;
    json_free(&d);
    return true;
}

// --- The session's active video -------------------------------------------------------------------------------------------
void mv_store_active(MvList* l, MocapSession* ms, float trim0, float trim1) {
    if (l->active < 0 || l->active >= l->count) return;
    MvItem* it = &l->items[l->active];
    if (!same_path(it->path, ms->video)) return;
    it->trim0 = trim0, it->trim1 = trim1;
    const MsPeople* p = ms->people;
    if (p && p->loaded && p->count > 0 && p->root[0]) {
        it->people = true;
        snprintf(it->root, sizeof it->root, "%s", p->root);
    } else if (ms->root[0] && !it->people)
        snprintf(it->root, sizeof it->root, "%s", ms->root);
}

void mv_activate(MvList* l, MocapSession* ms, int index, const MvSessionHooks* h) {
    if (index < 0 || index >= l->count) return;
    l->active = index;
    MvItem* it = &l->items[index];
    if (h && h->open_video) h->open_video(h->user, it->path);
    else ms_set_video(ms, it->path, it->trim0, it->trim1);
    float t1 = it->trim1 > it->trim0 ? it->trim1 : (float)it->duration;
    if (h && h->set_trim) h->set_trim(h->user, it->trim0, t1);
    ms->start = it->trim0, ms->end = t1;
    // what the session knew of it comes back: its group's people, its last result
    if (it->people && it->root[0]) {
        char err[256];
        if (!msp_load(ms, it->root, err, sizeof err)) it->people = false;
    }
    if (it->root[0]) snprintf(ms->root, sizeof ms->root, "%s", it->root);
    if (it->ntakes == 1 && it->takes[0].person < 0) {
        snprintf(ms->project, sizeof ms->project, "%s", it->takes[0].project);
        snprintf(ms->kind, sizeof ms->kind, "%s", it->kind);
    }
}

// --- The run --------------------------------------------------------------------------------------------------------------
bool mv_run_active(const MvRun* run) { return run->state == MVR_RUNNING; }

static bool start_item(MvList* l, MocapSession* ms, MvRun* run, const MvSessionHooks* h) {
    int i = run->order[run->at];
    MvItem* it = &l->items[i];
    mv_activate(l, ms, i, h);
    float t1 = it->trim1 > it->trim0 ? it->trim1 : (float)it->duration;
    // the whole video: no end (RGB MoCap measures it itself; the same project as the one-video flow's cache)
    ms_set_video(ms, it->path, it->trim0, t1 >= it->duration - 0.02 && it->trim0 <= 0.0f ? 0.0 : t1);
    run->phase = 0, run->take = 0;
    run->serial = ms->result_serial;
    char name[256];
    mv_file_name(it->path, name, sizeof name);
    snprintf(run->message, sizeof run->message, TR("Vídeo %d de %d: %s"), run->at + 1, run->n, name);
    if (it->content == MV_CONTENT_FACE) { // the face only: its clip prepared and the face tracked, no body
        snprintf(run->message, sizeof run->message, TR("Vídeo %d de %d: %s (só o rosto)"), run->at + 1, run->n, name);
        if (!ms_prepare_face(ms)) {
            snprintf(run->message, sizeof run->message, "%s: %s", name, ms->status);
            run->state = MVR_FAILED;
            return false;
        }
        return true;
    }
    if (!ms_reconstruct(ms)) {
        snprintf(run->message, sizeof run->message, "%s: %s", name, ms->status);
        run->state = MVR_FAILED;
        return false;
    }
    return true;
}

bool mv_run_start(MvList* l, MocapSession* ms, MvRun* run, const MvSessionHooks* h) {
    memset(run, 0, sizeof *run);
    if (ms_busy(ms)) {
        snprintf(run->message, sizeof run->message, "%s", TR("Espere o trabalho de agora terminar."));
        return false;
    }
    if (l->count <= 0) {
        snprintf(run->message, sizeof run->message, "%s", TR("Abra um vídeo primeiro."));
        return false;
    }
    // the references first, then their angles (a group's reference is ready when its angles finish)
    int refs[MV_MAX], ng = mv_groups(l, refs, MV_MAX);
    for (int g = 0; g < ng; g++) {
        int mem[MV_MAX], nm = mv_group(l, refs[g], mem, MV_MAX);
        for (int k = 0; k < nm; k++) run->order[run->n++] = mem[k];
    }
    run->state = MVR_RUNNING;
    return start_item(l, ms, run, h);
}

static bool file_exists(const char* p) {
    int64_t sz, mt;
    return tl_file_info(p, &sz, &mt);
}

// The run's result into the video's takes
static void record(MvItem* it, MocapSession* ms) {
    it->ntakes = 0;
    snprintf(it->kind, sizeof it->kind, "%s", ms->kind);
    const MsPeople* p = ms->people;
    if (p && p->finished == MSP_RECONSTRUCT && p->nplaced > 0) {
        snprintf(it->kind, sizeof it->kind, "%s", p->kind);
        double fps = p->fps > 0 ? p->fps : 30;
        for (int t = 0; t < p->nplaced && it->ntakes < MV_MAX_TAKES; t++) {
            const MspPlaced* pl = &p->placed[t];
            MvTake* k = &it->takes[it->ntakes++];
            memset(k, 0, sizeof *k);
            snprintf(k->project, sizeof k->project, "%s", pl->project);
            snprintf(k->name, sizeof k->name, "%s", pl->name);
            snprintf(k->color, sizeof k->color, "%s", pl->color);
            k->person = pl->person;
            k->start = p->start - it->trim0 + pl->first / fps;
            k->placed = pl->placed;
            memcpy(k->transform, pl->transform, sizeof k->transform);
        }
        it->people = true;
        snprintf(it->root, sizeof it->root, "%s", p->root);
    } else {
        MvTake* k = &it->takes[it->ntakes++];
        memset(k, 0, sizeof *k);
        snprintf(k->project, sizeof k->project, "%s", ms->project);
        k->person = -1;
        if (ms->root[0]) snprintf(it->root, sizeof it->root, "%s", ms->root);
    }
    it->result_serial++;
}

int mv_run_poll(MvList* l, MocapSession* ms, MvRun* run, const MvSessionHooks* h) {
    if (run->state != MVR_RUNNING) return run->state == MVR_DONE ? 0 : -1;
    if (ms_busy(ms)) return 1;
    MvItem* it = &l->items[run->order[run->at]];
    if (ms->result_serial == run->serial || ms->state != MS_DONE) { // the session stopped without a new result
        if (ms->state == MS_CANCELLED || ms->state == MS_FAILED) {
            char name[256];
            mv_file_name(it->path, name, sizeof name);
            snprintf(run->message, sizeof run->message, "%s: %s", name, ms->status);
            run->state = MVR_FAILED;
            return -1;
        }
        return 1;
    }
    run->serial = ms->result_serial;
    if (run->phase == 0) {
        record(it, ms);
        if (ms->people) ms->people->finished = MSP_NONE; // the list puts the takes in the scene, not the people panel
        run->phase = 1, run->take = 0;
        if (it->content == MV_CONTENT_FACE) run->take = it->ntakes; // no body: no 2D of the body to fit
    } else run->take++;
    // phase 1: the 2D (and the fit) of every take that lacks it: the session's fit step on that take
    while (run->take < it->ntakes) {
        char pts[1100];
        snprintf(pts, sizeof pts, "%s/tlender_points.npz", it->takes[run->take].project);
        if (!file_exists(pts)) {
            snprintf(ms->project, sizeof ms->project, "%s", it->takes[run->take].project);
            snprintf(ms->kind, sizeof ms->kind, "%s", it->kind);
            if (ms_fit_only(ms)) {
                run->serial = ms->result_serial;
                return 1;
            }
        }
        run->take++;
    }
    if (it->ntakes == 1) { // the session points at the video's own result again
        snprintf(ms->project, sizeof ms->project, "%s", it->takes[0].project);
        snprintf(ms->kind, sizeof ms->kind, "%s", it->kind);
    }
    if (++run->at >= run->n) {
        run->state = MVR_DONE;
        // the tab shows a video with the body at the end (a face-only one ran last: the session would point at its
        // project, which has no motion)
        if (it->content == MV_CONTENT_FACE)
            for (int k = 0; k < run->n; k++) {
                MvItem* b = &l->items[run->order[k]];
                if (b->content == MV_CONTENT_FACE || b->ntakes <= 0) continue;
                mv_activate(l, ms, run->order[k], h);
                snprintf(ms->project, sizeof ms->project, "%s", b->takes[0].project);
                snprintf(ms->kind, sizeof ms->kind, "%s", b->kind);
                break;
            }
        snprintf(run->message, sizeof run->message, TR("%d vídeos reconstruídos."), run->n);
        return 0;
    }
    return start_item(l, ms, run, h) ? 1 : -1;
}

void mv_run_cancel(MvRun* run, MocapSession* ms) {
    if (run->state != MVR_RUNNING) return;
    ms_cancel(ms);
    run->state = MVR_FAILED;
    snprintf(run->message, sizeof run->message, "%s", TR("Cancelado."));
}
