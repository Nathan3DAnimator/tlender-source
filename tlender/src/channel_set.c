// Channel sets (channel_set.h): named sets of animation channels and controls of the scene.
#include "channel_set.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

static ChannelSets* sets_of(const Scene* s) { return s->chsets; }

int channel_set_count(const Scene* s) { return sets_of(s) ? sets_of(s)->count : 0; }

ChannelSet* channel_set_get(Scene* s, int index) {
    ChannelSets* cs = sets_of(s);
    return cs && index >= 0 && index < cs->count ? &cs->sets[index] : NULL;
}

int channel_set_find(const Scene* s, const char* name) {
    const ChannelSets* cs = sets_of(s);
    for (int i = 0; cs && i < cs->count; i++)
        if (strcmp(cs->sets[i].name, name) == 0) return i;
    return -1;
}

static void unique_name(const Scene* s, int skip, const char* want, char* out, size_t cap) {
    snprintf(out, cap, "%s", want && want[0] ? want : "Set");
    for (char* c = out; *c; c++)
        if (*c == '\n' || *c == '\r') *c = ' ';
    char base[TL_CHSET_NAME_LEN];
    snprintf(base, sizeof base, "%.*s", (int)sizeof base - 5, out);
    for (int n = 1; n < 1000; n++) {
        int at = channel_set_find(s, out);
        if (at < 0 || at == skip) return;
        snprintf(out, cap, "%s.%03d", base, n);
    }
}

int channel_set_add(Scene* s, const char* name, int kind) {
    if (!s->chsets) {
        s->chsets = calloc(1, sizeof *s->chsets);
        if (!s->chsets) return -1;
        s->chsets->active = -1;
    }
    ChannelSets* cs = s->chsets;
    if (cs->count == cs->cap) {
        int cap = cs->cap ? cs->cap * 2 : 8;
        ChannelSet* ns = realloc(cs->sets, sizeof *ns * (size_t)cap);
        if (!ns) return -1;
        cs->sets = ns;
        cs->cap = cap;
    }
    ChannelSet* set = &cs->sets[cs->count];
    memset(set, 0, sizeof *set);
    unique_name(s, -1, name, set->name, sizeof set->name);
    set->kind = kind >= 0 && kind < CHSET_KIND_COUNT ? kind : CHSET_CHANNELS;
    return cs->count++;
}

void channel_set_remove(Scene* s, int index) {
    ChannelSets* cs = sets_of(s);
    if (!cs || index < 0 || index >= cs->count) return;
    free(cs->sets[index].items);
    memmove(&cs->sets[index], &cs->sets[index + 1], sizeof *cs->sets * (size_t)(cs->count - index - 1));
    cs->count--;
    if (cs->active == index) cs->active = -1;
    else if (cs->active > index) cs->active--;
}

void channel_set_rename(Scene* s, int index, const char* name) {
    ChannelSet* set = channel_set_get(s, index);
    if (!set || !name || !name[0]) return;
    char out[TL_CHSET_NAME_LEN];
    unique_name(s, index, name, out, sizeof out);
    snprintf(set->name, sizeof set->name, "%s", out);
}

int channel_set_active(const Scene* s) { return sets_of(s) ? sets_of(s)->active : -1; }

void channel_set_set_active(Scene* s, int index) {
    ChannelSets* cs = sets_of(s);
    if (cs) cs->active = index >= 0 && index < cs->count ? index : -1;
}

const ChannelSet* channel_set_filter(const Scene* s) {
    const ChannelSets* cs = sets_of(s);
    return cs && cs->active >= 0 && cs->active < cs->count ? &cs->sets[cs->active] : NULL;
}

void channel_sets_free(ChannelSets* cs) {
    if (!cs) return;
    for (int i = 0; i < cs->count; i++) free(cs->sets[i].items);
    free(cs->sets);
    free(cs);
}

ChannelSets* channel_sets_copy(const ChannelSets* cs) {
    if (!cs) return NULL;
    ChannelSets* out = calloc(1, sizeof *out);
    if (!out) return NULL;
    out->active = cs->active;
    if (cs->count) {
        out->sets = calloc((size_t)cs->count, sizeof *out->sets);
        if (!out->sets) {
            free(out);
            return NULL;
        }
        out->cap = cs->count;
    }
    for (int i = 0; i < cs->count; i++) {
        ChannelSet* d = &out->sets[i];
        *d = cs->sets[i];
        d->items = NULL;
        d->cap = 0;
        if (d->count) {
            d->items = malloc(sizeof *d->items * (size_t)d->count);
            if (!d->items) {
                out->count = i;
                channel_sets_free(out);
                return NULL;
            }
            memcpy(d->items, cs->sets[i].items, sizeof *d->items * (size_t)d->count);
            d->cap = d->count;
        }
        out->count = i + 1;
    }
    return out;
}

const char* channel_set_kind_name(int kind) {
    static const char* const names[CHSET_KIND_COUNT] = { N_("Canais"), N_("Controles"), N_("Personagem"), N_("Grupo de keys") };
    return names[kind >= 0 && kind < CHSET_KIND_COUNT ? kind : 0];
}

// --- Items ------------------------------------------------------------------------------------------------------------

static bool same_control(const ChannelSetItem* it, const char* object, const char* bone) {
    return strcmp(it->object, object) == 0 && strcmp(it->bone, bone) == 0;
}

static bool same_channel(const ChannelSetItem* it, int channel, const char* prop) {
    return it->channel == channel && (channel != CH_PROP || strcmp(it->prop, prop ? prop : "") == 0);
}

static void drop_item(ChannelSet* set, int i) {
    memmove(&set->items[i], &set->items[i + 1], sizeof *set->items * (size_t)(set->count - i - 1));
    set->count--;
}

bool channel_set_add_item(ChannelSet* set, const char* object, const char* bone, int channel, const char* prop) {
    if (!set) return false;
    if (!object) object = "";
    if (!bone) bone = "";
    if (channel != CHSET_ALL && (channel < 0 || channel >= CH_COUNT)) return false;
    for (int i = 0; i < set->count; i++) {
        const ChannelSetItem* it = &set->items[i];
        if (!same_control(it, object, bone)) continue;
        if (it->channel == CHSET_ALL || same_channel(it, channel, prop)) return false; // already covered
    }
    if (channel == CHSET_ALL) // the whole control replaces its single channels
        for (int i = set->count - 1; i >= 0; i--)
            if (same_control(&set->items[i], object, bone)) drop_item(set, i);
    if (set->count == set->cap) {
        int cap = set->cap ? set->cap * 2 : 16;
        ChannelSetItem* ni = realloc(set->items, sizeof *ni * (size_t)cap);
        if (!ni) return false;
        set->items = ni;
        set->cap = cap;
    }
    ChannelSetItem* it = &set->items[set->count++];
    memset(it, 0, sizeof *it);
    snprintf(it->object, sizeof it->object, "%s", object);
    snprintf(it->bone, sizeof it->bone, "%s", bone);
    if (channel == CH_PROP) snprintf(it->prop, sizeof it->prop, "%s", prop ? prop : "");
    it->channel = channel;
    return true;
}

bool channel_set_remove_item(ChannelSet* set, const char* object, const char* bone, int channel, const char* prop) {
    if (!set) return false;
    if (!object) object = "";
    if (!bone) bone = "";
    bool changed = false;
    for (int i = set->count - 1; i >= 0; i--) {
        const ChannelSetItem* it = &set->items[i];
        if (!same_control(it, object, bone)) continue;
        if (channel == CHSET_ALL || same_channel(it, channel, prop)) {
            drop_item(set, i);
            changed = true;
        }
    }
    return changed;
}

static bool object_matches(const ChannelSetItem* it, const char* object) {
    return !it->object[0] || strcmp(it->object, object ? object : "") == 0;
}

bool channel_set_has_channel(const ChannelSet* set, const char* object, const char* bone, int channel, const char* prop) {
    if (!set) return false;
    if (!bone) bone = "";
    for (int i = 0; i < set->count; i++) {
        const ChannelSetItem* it = &set->items[i];
        if (!object_matches(it, object) || strcmp(it->bone, bone) != 0) continue;
        if (it->channel == CHSET_ALL || same_channel(it, channel, prop)) return true;
    }
    return false;
}

bool channel_set_has_curve(const ChannelSet* set, const char* object, const FCurve* c) {
    return channel_set_has_channel(set, object, c->bone, c->channel, c->prop);
}

bool channel_set_has_control(const ChannelSet* set, const char* object, const char* bone) {
    if (!set) return false;
    if (!bone) bone = "";
    for (int i = 0; i < set->count; i++)
        if (object_matches(&set->items[i], object) && strcmp(set->items[i].bone, bone) == 0) return true;
    return false;
}

// --- From and to the selection --------------------------------------------------------------------------------------

typedef struct SelOp {
    ChannelSet* set;
    bool remove, keys; // keys: take the curves with selected keys (no channel is selected)
    bool any_channel;
    int changed;
} SelOp;

static void sel_any_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    if (r->curve->select) ((SelOp*)u)->any_channel = true;
}

static void sel_take_fn(Scene* s, const AnimCurveRef* r, void* u) {
    SelOp* op = u;
    const FCurve* c = r->curve;
    if (op->keys ? !fcurve_has_selected(c) : !c->select) return;
    if (r->object < 0) return; // the scene's own curves have no object to name
    const char* object = s->objects[r->object].name;
    bool ch = op->remove ? channel_set_remove_item(op->set, object, c->bone, c->channel, c->prop)
                         : channel_set_add_item(op->set, object, c->bone, c->channel, c->prop);
    if (ch) op->changed++;
}

static int selected_channels(Scene* s, int set, const AnimFilter* f, bool remove) {
    SelOp op = { channel_set_get(s, set), remove, false, false, 0 };
    if (!op.set || !f) return 0;
    AnimFilter all = *f;
    all.set = NULL;
    anim_each_curve(s, &all, sel_any_fn, &op);
    op.keys = !op.any_channel;
    anim_each_curve(s, &all, sel_take_fn, &op);
    return op.changed;
}

int channel_set_add_selected_channels(Scene* s, int set, const AnimFilter* f) { return selected_channels(s, set, f, false); }
int channel_set_remove_selected_channels(Scene* s, int set, const AnimFilter* f) { return selected_channels(s, set, f, true); }

int channel_set_add_selected_controls(Scene* s, int set, int posed) {
    ChannelSet* cset = channel_set_get(s, set);
    if (!cset) return 0;
    int n = 0;
    if (posed >= 0 && posed < s->object_count) {
        const Armature* a = anim_object_armature(s, posed);
        for (int b = 0; a && b < a->bone_count; b++)
            if (a->bones[b].select && channel_set_add_item(cset, s->objects[posed].name, a->bones[b].name, CHSET_ALL, NULL)) n++;
        return n;
    }
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && channel_set_add_item(cset, s->objects[i].name, "", CHSET_ALL, NULL)) n++;
    return n;
}

int channel_set_add_character(Scene* s, int set, int object) {
    ChannelSet* cset = channel_set_get(s, set);
    if (!cset || object < 0 || object >= s->object_count) return 0;
    const char* name = s->objects[object].name;
    int n = channel_set_add_item(cset, name, "", CHSET_ALL, NULL) ? 1 : 0;
    const Armature* a = anim_object_armature(s, object);
    for (int b = 0; a && b < a->bone_count; b++)
        if (channel_set_add_item(cset, name, a->bones[b].name, CHSET_ALL, NULL)) n++;
    return n;
}

int channel_set_select_controls(Scene* s, int set, bool extend) {
    const ChannelSet* cset = channel_set_get(s, set);
    if (!cset) return 0;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        Armature* a = anim_object_armature(s, i);
        bool bones = false; // the set names bones of this object: only then is its bone selection replaced
        for (int b = 0; a && b < a->bone_count && !bones; b++) bones = channel_set_has_control(cset, o->name, a->bones[b].name);
        if (bones)
            for (int b = 0; b < a->bone_count; b++) {
                bool in = channel_set_has_control(cset, o->name, a->bones[b].name);
                if (in && !a->bones[b].select) a->bones[b].select = true;
                else if (!in && !extend) a->bones[b].select = false;
                if (in) {
                    a->active = b;
                    n++;
                }
            }
        bool self = channel_set_has_control(cset, o->name, "");
        if (self) {
            o->selected = true;
            s->active = i;
            n++;
        } else if (!extend && !bones) {
            o->selected = false;
        }
    }
    return n;
}

void channel_sets_rename_object(Scene* s, const char* from, const char* to) {
    ChannelSets* cs = sets_of(s);
    if (!cs || !from || !to || !from[0]) return;
    for (int i = 0; i < cs->count; i++)
        for (int k = 0; k < cs->sets[i].count; k++) {
            ChannelSetItem* it = &cs->sets[i].items[k];
            if (strcmp(it->object, from) == 0) snprintf(it->object, sizeof it->object, "%s", to);
        }
}

void channel_sets_rename_bone(Scene* s, const char* object, const char* from, const char* to) {
    ChannelSets* cs = sets_of(s);
    if (!cs || !from || !to || !from[0]) return;
    for (int i = 0; i < cs->count; i++)
        for (int k = 0; k < cs->sets[i].count; k++) {
            ChannelSetItem* it = &cs->sets[i].items[k];
            if (strcmp(it->bone, from) != 0) continue;
            if (it->object[0] && object && strcmp(it->object, object) != 0) continue;
            snprintf(it->bone, sizeof it->bone, "%s", to);
        }
}
