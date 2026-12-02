// The Channel Box (channel_box.h): the channels of the selected objects, their states and the batch edits.
#include "channel_box.h"

#include <math.h>
#include <string.h>

#include "anim.h"
#include "collection.h"
#include "i18n.h"

static const char* const LABELS[CB_COUNT] = { N_("Localização X"), N_("Localização Y"), N_("Localização Z"), N_("Rotação X"),  N_("Rotação Y"),
                                              N_("Rotação Z"),     N_("Escala X"),      N_("Escala Y"),      N_("Escala Z"),   N_("Visibilidade") };

const char* cb_label(int ch) { return ch >= 0 && ch < CB_COUNT ? LABELS[ch] : ""; }
int cb_anim_channel(int ch) { return ch >= CB_TX && ch <= CB_SZ ? CH_LOC_X + (ch - CB_TX) : -1; }
bool cb_is_angle(int ch) { return ch >= CB_RX && ch <= CB_RZ; }

static float* field(Object* o, int ch) {
    float* base = ch <= CB_TZ ? &o->loc.x : ch <= CB_RZ ? &o->rot.x : &o->scale.x;
    return base + (ch - CB_TX) % 3;
}

float cb_get(const Scene* s, int object, int ch) {
    if (object < 0 || object >= s->object_count || ch < 0 || ch >= CB_COUNT) return 0.0f;
    const Object* o = &s->objects[object];
    if (ch == CB_VIS) return o->hide ? 0.0f : 1.0f;
    float v = *field((Object*)o, ch);
    return cb_is_angle(ch) ? TL_RAD2DEG(v) : v;
}

void cb_set(Scene* s, int object, int ch, float value) {
    if (object < 0 || object >= s->object_count || ch < 0 || ch >= CB_COUNT) return;
    if (ch == CB_VIS) {
        object_set_hidden(s, object, value < 0.5f);
        return;
    }
    *field(&s->objects[object], ch) = cb_is_angle(ch) ? TL_DEG2RAD(value) : value;
}

int cb_objects(const Scene* s, int* out, int cap) {
    int n = 0;
    bool active = s->active >= 0 && s->active < s->object_count && s->objects[s->active].selected;
    if (active) {
        if (out && n < cap) out[n] = s->active;
        n++;
    }
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected || (active && i == s->active)) continue;
        if (out && n < cap) out[n] = i;
        n++;
    }
    return n;
}

bool cb_mixed(const Scene* s, int ch) {
    bool any = false;
    float first = 0.0f;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        float v = cb_get(s, i, ch);
        if (!any) first = v;
        else if (fabsf(v - first) > 1e-5f) return true;
        any = true;
    }
    return false;
}

int cb_set_selected(Scene* s, int ch, float value) {
    int changed = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected || fabsf(cb_get(s, i, ch) - value) < 1e-7f) continue;
        cb_set(s, i, ch, value);
        changed++;
    }
    return changed;
}

int cb_add_selected(Scene* s, unsigned ch_mask, float amount) {
    int changed = 0;
    if (amount == 0.0f) return 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        for (int ch = 0; ch < CB_VIS; ch++) {
            if (!(ch_mask & (1u << ch))) continue;
            cb_set(s, i, ch, cb_get(s, i, ch) + amount);
            changed++;
        }
    }
    return changed;
}

int cb_state(const Scene* s, int object, int ch, float frame) {
    int ac = cb_anim_channel(ch);
    if (ac < 0 || object < 0 || object >= s->object_count) return CB_STATE_STATIC;
    const Action* act = anim_object_action((Scene*)s, object, s->layer_active, false); // a lookup: nothing is created
    const FCurve* c = act ? action_find_curve_c(act, "", ac, NULL) : NULL;
    if (!c || c->count == 0) return CB_STATE_STATIC;
    return fcurve_find_key(c, frame) >= 0 ? CB_STATE_KEYED : CB_STATE_ANIMATED;
}

int cb_state_selected(const Scene* s, int ch, float frame) {
    int state = CB_STATE_STATIC;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        int st = cb_state(s, i, ch, frame);
        if (st > state) state = st;
    }
    return state;
}

static unsigned anim_mask(unsigned ch_mask) {
    unsigned m = 0;
    for (int ch = 0; ch < CB_VIS; ch++)
        if (ch_mask & (1u << ch)) m |= 1u << cb_anim_channel(ch);
    return m;
}

int cb_key_selected(Scene* s, unsigned ch_mask, float frame) {
    unsigned m = anim_mask(ch_mask);
    int keyed = 0;
    for (int i = 0; m && i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        int k = anim_key_object_channels(s, i, frame, m, s->layer_active, 0);
        if (k > 0) keyed += k;
    }
    return keyed;
}

int cb_delete_anim_selected(Scene* s, unsigned ch_mask) {
    unsigned m = anim_mask(ch_mask);
    int removed = 0;
    for (int i = 0; m && i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        Action* act = anim_object_action(s, i, s->layer_active, false);
        if (!act) continue;
        int before = removed;
        for (int c = act->curve_count - 1; c >= 0; c--) {
            const FCurve* cu = &act->curves[c];
            if (cu->bone[0] || cu->channel == CH_PROP || cu->lock || !(m & (1u << cu->channel))) continue;
            action_remove_curve(act, c);
            removed++;
        }
        if (removed != before) action_touch(act);
    }
    return removed;
}

int cb_unkey_selected(Scene* s, unsigned ch_mask, float frame) {
    unsigned m = anim_mask(ch_mask);
    int removed = 0;
    for (int i = 0; m && i < s->object_count; i++)
        if (s->objects[i].selected) removed += anim_unkey_object_channels(s, i, frame, m, s->layer_active);
    return removed;
}
