// Takes (takes.h; plan item I37).
#include "takes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

TakeList* takes_ensure(Scene* s) {
    if (s->takes) return s->takes;
    TakeList* l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->applied = -1;
    s->takes = l;
    return l;
}

static void unique_name(const TakeList* l, int except, const char* want, char* out) {
    snprintf(out, TL_TAKE_NAME_LEN, "%s", want);
    for (int n = 1; n < 100000; n++) {
        bool taken = false;
        for (int i = 0; i < l->count && !taken; i++) taken = i != except && strcmp(l->takes[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, TL_TAKE_NAME_LEN, "%.*s.%03d", TL_TAKE_NAME_LEN - 6, want, n);
    }
}

int take_add(Scene* s, const char* name) {
    TakeList* l = takes_ensure(s);
    if (!l || l->count >= TL_MAX_TAKES) return -1;
    Take* t = &l->takes[l->count];
    memset(t, 0, sizeof *t);
    char want[TL_TAKE_NAME_LEN];
    if (name && name[0]) snprintf(want, sizeof want, "%s", name);
    else snprintf(want, sizeof want, "Take %d", l->count + 1);
    unique_name(l, -1, want, t->name);
    t->enabled = true;
    l->active = l->count;
    return l->count++;
}

void take_remove(Scene* s, int index) {
    TakeList* l = s->takes;
    if (!l || index < 0 || index >= l->count) return;
    memmove(l->takes + index, l->takes + index + 1, sizeof *l->takes * (size_t)(l->count - index - 1));
    l->count--;
    if (l->active > index || l->active >= l->count) l->active--;
    if (l->active < 0) l->active = 0;
    if (l->applied == index) l->applied = -1;
    else if (l->applied > index) l->applied--;
}

void take_rename(Scene* s, int index, const char* name) {
    TakeList* l = s->takes;
    if (!l || index < 0 || index >= l->count || !name || !name[0]) return;
    char out[TL_TAKE_NAME_LEN];
    unique_name(l, index, name, out);
    memcpy(l->takes[index].name, out, sizeof out);
}

int take_find(const Scene* s, const char* name) {
    const TakeList* l = s->takes;
    for (int i = 0; l && name && name[0] && i < l->count; i++)
        if (strcmp(l->takes[i].name, name) == 0) return i;
    return -1;
}

static int object_by_name(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int material_by_name(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

int take_capture(Scene* s, int index, int camera, bool all_when_none) {
    TakeList* l = s->takes;
    if (!l || index < 0 || index >= l->count) return -1;
    Take* t = &l->takes[index];
    if (camera >= 0 && camera < s->object_count && s->objects[camera].type == OBJ_CAMERA) snprintf(t->camera, sizeof t->camera, "%s", s->objects[camera].name);
    int selected = 0;
    for (int i = 0; i < s->object_count; i++) selected += s->objects[i].selected ? 1 : 0;
    // the overrides of the objects captured now are written again; the others stay
    Take next = *t;
    next.ov_count = 0;
    for (int k = 0; k < t->ov_count; k++) {
        int o = object_by_name(s, t->ov[k].object);
        bool again = o >= 0 && (s->objects[o].selected || (!selected && all_when_none));
        if (!again) next.ov[next.ov_count++] = t->ov[k];
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!(o->selected || (!selected && all_when_none)) || o->type == OBJ_CAMERA) continue;
        if (object_has_material_slots(o)) {
            for (int sl = 0; sl < TL_MAX_SLOTS; sl++) {
                int mi = o->mat_slots[sl];
                if (mi < 0 || mi >= s->material_count) continue;
                if (next.ov_count >= TL_TAKE_OVERRIDES) return -1;
                TakeOverride* ov = &next.ov[next.ov_count++];
                memset(ov, 0, sizeof *ov);
                ov->kind = TAKE_OV_MATERIAL;
                ov->slot = (int16_t)sl;
                snprintf(ov->object, sizeof ov->object, "%s", o->name);
                snprintf(ov->material, sizeof ov->material, "%s", s->materials[mi].name);
            }
        }
        if (next.ov_count >= TL_TAKE_OVERRIDES) return -1;
        TakeOverride* ov = &next.ov[next.ov_count++];
        memset(ov, 0, sizeof *ov);
        ov->kind = TAKE_OV_HIDE_RENDER;
        ov->hide = o->hide_render;
        snprintf(ov->object, sizeof ov->object, "%s", o->name);
    }
    *t = next;
    return t->ov_count;
}

bool take_apply(Scene* s, int index, int* missing) {
    TakeList* l = s->takes;
    if (missing) *missing = 0;
    if (!l || index < 0 || index >= l->count) return false;
    const Take* t = &l->takes[index];
    int miss = 0;
    for (int k = 0; k < t->ov_count; k++) {
        const TakeOverride* ov = &t->ov[k];
        int o = object_by_name(s, ov->object);
        if (o < 0) {
            miss++;
            continue;
        }
        if (ov->kind == TAKE_OV_MATERIAL) {
            int mi = ov->material[0] ? material_by_name(s, ov->material) : -1;
            if (ov->material[0] && mi < 0) {
                miss++;
                continue;
            }
            if (ov->slot >= 0 && ov->slot < TL_MAX_SLOTS) s->objects[o].mat_slots[ov->slot] = mi;
        } else if (ov->kind == TAKE_OV_HIDE_RENDER) {
            s->objects[o].hide_render = ov->hide;
        }
    }
    if (t->samples > 0) s->render.samples = t->samples;
    if (t->percent > 0) s->render.res_percent = t->percent;
    if (t->camera[0] && (object_by_name(s, t->camera) < 0 || s->objects[object_by_name(s, t->camera)].type != OBJ_CAMERA)) miss++;
    l->applied = index;
    if (missing) *missing = miss;
    return true;
}

int takes_camera(const Scene* s) {
    const TakeList* l = s->takes;
    if (!l || l->applied < 0 || l->applied >= l->count || !l->takes[l->applied].camera[0]) return -1;
    int o = object_by_name(s, l->takes[l->applied].camera);
    return o >= 0 && s->objects[o].type == OBJ_CAMERA ? o : -1;
}

struct TakeBase {
    int count;
    int samples, percent;
    struct {
        char name[TL_NAME_LEN];
        bool hide_render;
        int mat_slots[TL_MAX_SLOTS];
    }* ob;
};

TakeBase* takes_base_capture(const Scene* s) {
    TakeBase* b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->ob = calloc(s->object_count ? (size_t)s->object_count : 1, sizeof *b->ob);
    if (!b->ob) {
        free(b);
        return NULL;
    }
    b->count = s->object_count;
    b->samples = s->render.samples;
    b->percent = s->render.res_percent;
    for (int i = 0; i < s->object_count; i++) {
        memcpy(b->ob[i].name, s->objects[i].name, sizeof b->ob[i].name);
        b->ob[i].hide_render = s->objects[i].hide_render;
        memcpy(b->ob[i].mat_slots, s->objects[i].mat_slots, sizeof b->ob[i].mat_slots);
    }
    return b;
}

void takes_base_restore(Scene* s, const TakeBase* b) {
    if (!b) return;
    for (int i = 0; i < b->count && i < s->object_count; i++) {
        if (strcmp(b->ob[i].name, s->objects[i].name) != 0) continue;
        s->objects[i].hide_render = b->ob[i].hide_render;
        memcpy(s->objects[i].mat_slots, b->ob[i].mat_slots, sizeof b->ob[i].mat_slots);
    }
    s->render.samples = b->samples;
    s->render.res_percent = b->percent;
    if (s->takes) s->takes->applied = -1;
}

void takes_base_free(TakeBase* b) {
    if (!b) return;
    free(b->ob);
    free(b);
}

void take_file_name(const Take* t, char* out, int cap) {
    int n = 0;
    for (const unsigned char* p = (const unsigned char*)t->name; *p && n + 1 < cap; p++) {
        unsigned char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        out[n++] = ok ? (char)c : '_';
    }
    if (!n && cap > 1) out[n++] = '_';
    out[n] = '\0';
}

void takes_object_renamed(Scene* s, const char* from, const char* to) {
    TakeList* l = s->takes;
    if (!l || !from || !from[0]) return;
    for (int i = 0; i < l->count; i++) {
        Take* t = &l->takes[i];
        if (strcmp(t->camera, from) == 0) snprintf(t->camera, sizeof t->camera, "%s", to);
        for (int k = 0; k < t->ov_count; k++)
            if (strcmp(t->ov[k].object, from) == 0) snprintf(t->ov[k].object, sizeof t->ov[k].object, "%s", to);
    }
}

void takes_material_renamed(Scene* s, const char* from, const char* to) {
    TakeList* l = s->takes;
    if (!l || !from || !from[0]) return;
    for (int i = 0; i < l->count; i++) {
        Take* t = &l->takes[i];
        for (int k = 0; k < t->ov_count; k++)
            if (t->ov[k].kind == TAKE_OV_MATERIAL && strcmp(t->ov[k].material, from) == 0) snprintf(t->ov[k].material, sizeof t->ov[k].material, "%s", to);
    }
}
