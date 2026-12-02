// The shots of a scene (shots.h; plan item P4).
#include "shots.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ShotList* shots_ensure(Scene* s) {
    if (s->shots) return s->shots;
    ShotList* l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->use = true;
    s->shots = l;
    return l;
}

static void unique_name(const ShotList* l, int except, const char* want, char* out) {
    snprintf(out, TL_SHOT_NAME_LEN, "%s", want);
    for (int n = 1; n < 100000; n++) {
        bool taken = false;
        for (int i = 0; i < l->count && !taken; i++) taken = i != except && strcmp(l->shots[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, TL_SHOT_NAME_LEN, "%.*s.%03d", TL_SHOT_NAME_LEN - 6, want, n);
    }
}

// The shot at `index` goes where its start puts it; returns where
static int sort_shot(ShotList* l, int index) {
    Shot sh = l->shots[index];
    int i = index;
    while (i > 0 && l->shots[i - 1].start > sh.start) l->shots[i] = l->shots[i - 1], i--;
    while (i + 1 < l->count && l->shots[i + 1].start < sh.start) l->shots[i] = l->shots[i + 1], i++;
    l->shots[i] = sh;
    if (l->active == index) l->active = i;
    else if (index < i && l->active > index && l->active <= i) l->active--;
    else if (index > i && l->active >= i && l->active < index) l->active++;
    return i;
}

int shot_add(Scene* s, const char* name, int start, int end, int camera) {
    ShotList* l = shots_ensure(s);
    if (!l || l->count >= TL_MAX_SHOTS) return -1;
    Shot* sh = &l->shots[l->count];
    memset(sh, 0, sizeof *sh);
    char want[TL_SHOT_NAME_LEN];
    if (name && name[0]) snprintf(want, sizeof want, "%s", name);
    else snprintf(want, sizeof want, "sh%03d", (l->count + 1) * 10);
    unique_name(l, -1, want, sh->name);
    sh->start = start;
    sh->end = end < start ? start : end;
    sh->enabled = true;
    if (camera >= 0 && camera < s->object_count) snprintf(sh->camera, sizeof sh->camera, "%s", s->objects[camera].name);
    l->count++;
    l->active = l->count - 1;
    return sort_shot(l, l->count - 1);
}

void shot_remove(Scene* s, int index) {
    ShotList* l = s->shots;
    if (!l || index < 0 || index >= l->count) return;
    memmove(l->shots + index, l->shots + index + 1, sizeof *l->shots * (size_t)(l->count - index - 1));
    l->count--;
    if (l->active > index || l->active >= l->count) l->active--;
    if (l->active < 0) l->active = 0;
}

void shot_rename(Scene* s, int index, const char* name) {
    ShotList* l = s->shots;
    if (!l || index < 0 || index >= l->count || !name || !name[0]) return;
    char out[TL_SHOT_NAME_LEN];
    unique_name(l, index, name, out);
    memcpy(l->shots[index].name, out, sizeof out);
}

int shot_set_range(Scene* s, int index, int start, int end) {
    ShotList* l = s->shots;
    if (!l || index < 0 || index >= l->count) return -1;
    l->shots[index].start = start;
    l->shots[index].end = end < start ? start : end;
    return sort_shot(l, index);
}

void shot_set_camera(Scene* s, int index, int camera) {
    ShotList* l = s->shots;
    if (!l || index < 0 || index >= l->count) return;
    if (camera >= 0 && camera < s->object_count) snprintf(l->shots[index].camera, sizeof l->shots[index].camera, "%s", s->objects[camera].name);
    else l->shots[index].camera[0] = '\0';
}

int shot_at(const Scene* s, int frame) {
    const ShotList* l = s->shots;
    int found = -1;
    for (int i = 0; l && i < l->count; i++)
        if (l->shots[i].start <= frame && frame <= l->shots[i].end) found = i; // an overlap: the later shot cuts in
    return found;
}

int shots_camera_at(const Scene* s, int frame) {
    const ShotList* l = s->shots;
    if (!l || !l->use || !l->count) return -1;
    int i = shot_at(s, frame);
    if (i < 0 || !l->shots[i].camera[0]) return -1;
    for (int o = 0; o < s->object_count; o++)
        if (s->objects[o].type == OBJ_CAMERA && strcmp(s->objects[o].name, l->shots[i].camera) == 0) return o;
    return -1;
}

void shot_file_name(const Shot* sh, char* out, int cap) {
    int n = 0;
    for (const unsigned char* p = (const unsigned char*)sh->name; *p && n + 1 < cap; p++) {
        unsigned char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        out[n++] = ok ? (char)c : '_';
    }
    if (!n && cap > 1) out[n++] = '_';
    out[n] = '\0';
}

void shots_object_renamed(Scene* s, const char* from, const char* to) {
    ShotList* l = s->shots;
    if (!l || !from || !from[0]) return;
    for (int i = 0; i < l->count; i++)
        if (strcmp(l->shots[i].camera, from) == 0) snprintf(l->shots[i].camera, sizeof l->shots[i].camera, "%s", to);
}

// --- Camera markers ------------------------------------------------------------------------------------------------

int marker_camera_object(const Scene* s, const TimeMarker* m) {
    if (!m->camera[0]) return -1;
    for (int o = 0; o < s->object_count; o++) {
        const Object* ob = &s->objects[o];
        if (strcmp(ob->name, m->camera) != 0) continue;
        return ob->type == OBJ_CAMERA && !ob->hide_render ? o : -1;
    }
    return -1;
}

int markers_camera_at(const Scene* s, int frame) {
    if (!s->marker_count) return -1;
    // The last marker at or before the frame (the first one in the list on a tie), else the earliest one; a marker
    // whose camera does not resolve is passed over (the next best one counts)
    int best = -1, best_cam = -1, first = -1, first_cam = -1;
    for (int i = 0; i < s->marker_count; i++) {
        const TimeMarker* m = &s->markers[i];
        if (!m->camera[0]) continue;
        bool at_or_before = m->frame <= frame, better = best < 0 || m->frame > s->markers[best].frame;
        bool earlier = first < 0 || m->frame < s->markers[first].frame;
        if (!(at_or_before && better) && !earlier) continue;
        int cam = marker_camera_object(s, m);
        if (cam < 0) continue;
        if (at_or_before && better) best = i, best_cam = cam;
        if (earlier) first = i, first_cam = cam;
    }
    return best >= 0 ? best_cam : first_cam;
}

int markers_camera_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->marker_count; i++) n += s->markers[i].camera[0] != 0;
    return n;
}

int marker_camera_bind(Scene* s, int frame, int camera) {
    if (camera < 0 || camera >= s->object_count || s->objects[camera].type != OBJ_CAMERA) return -1;
    int at = -1;
    for (int i = 0; i < s->marker_count && at < 0; i++)
        if (s->markers[i].frame == frame) at = i;
    if (at < 0) {
        if (s->marker_count == s->marker_cap) {
            int cap = s->marker_cap ? s->marker_cap * 2 : 16;
            TimeMarker* nm = realloc(s->markers, sizeof *nm * (size_t)cap);
            if (!nm) return -1;
            s->markers = nm;
            s->marker_cap = cap;
        }
        at = s->marker_count++;
        memset(&s->markers[at], 0, sizeof s->markers[at]);
        s->markers[at].frame = frame;
    }
    for (int i = 0; i < s->marker_count; i++) s->markers[i].select = i == at;
    snprintf(s->markers[at].camera, sizeof s->markers[at].camera, "%s", s->objects[camera].name);
    return at;
}

int markers_camera_unbind_selected(Scene* s) {
    int n = 0;
    for (int i = 0; i < s->marker_count; i++)
        if (s->markers[i].select && s->markers[i].camera[0]) {
            s->markers[i].camera[0] = '\0';
            n++;
        }
    return n;
}

void marker_label(const TimeMarker* m, char* out, int cap) {
    if (cap <= 0) return;
    if (!m->camera[0]) snprintf(out, (size_t)cap, "%s", m->name);
    else if (!m->name[0] || strcmp(m->name, m->camera) == 0) snprintf(out, (size_t)cap, "%s", m->camera);
    else snprintf(out, (size_t)cap, "%s (%s)", m->name, m->camera);
}

void markers_object_renamed(Scene* s, const char* from, const char* to) {
    if (!from || !from[0]) return;
    for (int i = 0; i < s->marker_count; i++)
        if (strcmp(s->markers[i].camera, from) == 0) snprintf(s->markers[i].camera, sizeof s->markers[i].camera, "%s", to);
}
