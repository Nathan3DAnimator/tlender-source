// Channel list of the animation editors (see anim_channels.h). The selection rules follow Blender's
// anim_channels_edit.cc (click_select_channel_fcurve / _group / _object, animchannel_select_range) and the
// Graph Editor's hide and reveal (graph_ops.cc).
#include "anim_channels.h"
#include "animprop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "shapekey.h"

void anim_channels_init(AnimChannels* ch) {
    memset(ch, 0, sizeof *ch);
    ch->active_group = -1;
}

void anim_channels_free(AnimChannels* ch) {
    free(ch->rows);
    free(ch->refs);
    ch->rows = NULL;
    ch->refs = NULL;
    ch->row_count = ch->row_cap = ch->ref_count = ch->ref_cap = 0;
}

static bool key_in(const int* keys, int n, int key) {
    for (int i = 0; i < n; i++)
        if (keys[i] == key) return true;
    return false;
}

static void key_set(int* keys, int* n, int key, bool on) {
    for (int i = 0; i < *n; i++)
        if (keys[i] == key) {
            if (!on) keys[i] = keys[--*n];
            return;
        }
    if (on && *n < ANIM_CHAN_KEYS) keys[(*n)++] = key;
}

int anim_row_key(const AnimRow* r) {
    if (r->kind == AROW_OBJECT) return r->object * 4096;
    if (r->kind == AROW_BONE) return r->object * 4096 + r->bone + 1;
    return -1;
}

void anim_channels_toggle_expand(AnimChannels* ch, const AnimRow* r) {
    int key = anim_row_key(r);
    if (key >= 0) key_set(ch->toggled, &ch->toggled_count, key, !key_in(ch->toggled, ch->toggled_count, key));
}

static AnimRow* row_push(AnimChannels* ch) {
    if (ch->row_count == ch->row_cap) {
        int cap = ch->row_cap ? ch->row_cap * 2 : 64;
        AnimRow* r = realloc(ch->rows, sizeof *r * (size_t)cap);
        if (!r) return NULL;
        ch->rows = r;
        ch->row_cap = cap;
    }
    AnimRow* r = &ch->rows[ch->row_count++];
    memset(r, 0, sizeof *r);
    r->bone = -1;
    return r;
}

static void ref_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    AnimChannels* ch = u;
    if (ch->ref_count == ch->ref_cap) {
        int cap = ch->ref_cap ? ch->ref_cap * 2 : 256;
        AnimCurveRef* n = realloc(ch->refs, sizeof *n * (size_t)cap);
        if (!n) return;
        ch->refs = n;
        ch->ref_cap = cap;
    }
    ch->refs[ch->ref_count++] = *r;
}

static void curve_label(const FCurve* c, bool bone, char* out, size_t cap) {
    static const char* AX = "XYZ";
    if (c->channel <= CH_LOC_Z) snprintf(out, cap, "%s %c", TR("Localização"), AX[c->channel]);
    else if (c->channel <= CH_ROT_Z) snprintf(out, cap, "%s %c", bone ? TR("Quatérnio") : TR("Rotação"), AX[c->channel - CH_ROT_X]);
    else if (c->channel <= CH_SCALE_Z) snprintf(out, cap, "%s %c", TR("Escala"), AX[c->channel - CH_SCALE_X]);
    else if (c->channel == CH_ROT_W) snprintf(out, cap, "%s W", TR("Quatérnio"));
    else if (strncmp(c->prop, "con", 3) == 0) snprintf(out, cap, "%s %s", TR("Influência"), c->prop + 3);
    else if (!shapekey_parse_value_path(c->prop, out, (int)cap)) snprintf(out, cap, "%s", c->prop); // a shape key: its name
}

void anim_channels_build(AnimChannels* ch, Scene* s, const AnimFilter* f, bool summary, bool layer_names) {
    ch->row_count = 0;
    ch->ref_count = 0;
    anim_each_curve(s, f, ref_fn, ch);
    if (summary) {
        AnimRow* r = row_push(ch);
        if (!r) return;
        r->kind = AROW_SUMMARY;
        r->object = -1;
        r->count = ch->ref_count;
        snprintf(r->label, sizeof r->label, "%s", TR("Resumo"));
    }
    int i = 0;
    while (i < ch->ref_count) {
        int obj = ch->refs[i].object, j = i;
        while (j < ch->ref_count && ch->refs[j].object == obj) j++;
        // The object's run [i, j): sorted so each target's curves (by bone index, the object first) stay together.
        for (int a = i + 1; a < j; a++) { // insertion sort, stable
            AnimCurveRef t = ch->refs[a];
            int b = a - 1;
            while (b >= i && (ch->refs[b].bone > t.bone || (ch->refs[b].bone == t.bone && ch->refs[b].layer > t.layer))) {
                ch->refs[b + 1] = ch->refs[b];
                b--;
            }
            ch->refs[b + 1] = t;
        }
        AnimRow* ro = row_push(ch);
        if (!ro) return;
        ro->kind = AROW_OBJECT;
        ro->object = obj;
        ro->first = i;
        ro->count = j - i;
        ro->expandable = true;
        ro->expanded = !key_in(ch->toggled, ch->toggled_count, obj * 4096);
        snprintf(ro->label, sizeof ro->label, "%s", obj == TL_OWNER_SCENE ? TR("Cena") : s->objects[obj].name);
        if (ro->expanded) {
            int k = i;
            Armature* arm = anim_object_armature(s, obj);
            while (k < j) {
                int bone = ch->refs[k].bone, e = k;
                while (e < j && ch->refs[e].bone == bone) e++;
                if (bone >= 0 && arm) {
                    AnimRow* rb = row_push(ch);
                    if (!rb) return;
                    rb->kind = AROW_BONE;
                    rb->object = obj;
                    rb->bone = bone;
                    rb->first = k;
                    rb->count = e - k;
                    rb->indent = 1;
                    rb->expandable = true;
                    rb->expanded = key_in(ch->toggled, ch->toggled_count, obj * 4096 + bone + 1);
                    snprintf(rb->label, sizeof rb->label, "%s", arm->bones[bone].name);
                    if (!rb->expanded) {
                        k = e;
                        continue;
                    }
                }
                for (int c = k; c < e; c++) {
                    AnimRow* rc = row_push(ch);
                    if (!rc) return;
                    rc->kind = AROW_CURVE;
                    rc->object = obj;
                    rc->bone = bone;
                    rc->layer = ch->refs[c].layer;
                    rc->curve = ch->refs[c].curve;
                    rc->action = ch->refs[c].action;
                    rc->first = c;
                    rc->count = 1;
                    rc->indent = bone >= 0 ? 2 : 1;
                    curve_label(rc->curve, bone >= 0, rc->label, sizeof rc->label);
                    char full[200]; // an animatable property (animprop.h): its name without the owner's
                    if (bone < 0 && rc->curve->channel == CH_PROP && animprop_label(s, obj, rc->curve->prop, full, sizeof full)) {
                        const char* rest = strstr(full, " > ");
                        snprintf(rc->label, sizeof rc->label, "%s", rest ? rest + 3 : full);
                    }
                    if (layer_names) {
                        size_t len = strlen(rc->label);
                        snprintf(rc->label + len, sizeof rc->label - len, "  [%s]", s->layers[rc->layer].name);
                    }
                }
                k = e;
            }
        }
        i = j;
    }
}

bool anim_row_selected(const AnimChannels* ch, const Scene* s, const AnimRow* r) {
    switch (r->kind) {
    case AROW_CURVE: return r->curve->select;
    case AROW_BONE: return key_in(ch->group_sel, ch->group_sel_count, anim_row_key(r));
    case AROW_OBJECT: return r->object >= 0 && r->object < s->object_count && s->objects[r->object].selected;
    default: return false;
    }
}

bool anim_row_visible(const AnimChannels* ch, const AnimRow* r) {
    for (int c = r->first; c < r->first + r->count; c++)
        if (!ch->refs[c].curve->hide) return true;
    return false;
}

void anim_row_set_visible(AnimChannels* ch, const AnimRow* r, bool visible) {
    for (int c = r->first; c < r->first + r->count; c++) ch->refs[c].curve->hide = !visible;
}

void anim_channels_deselect(AnimChannels* ch) {
    for (int c = 0; c < ch->ref_count; c++) ch->refs[c].curve->select = false;
    ch->group_sel_count = 0;
}

static void set_row_selected(AnimChannels* ch, Scene* s, const AnimRow* r, bool on, bool map_bones) {
    if (r->kind == AROW_CURVE) {
        r->curve->select = on;
    } else if (r->kind == AROW_BONE) {
        key_set(ch->group_sel, &ch->group_sel_count, anim_row_key(r), on);
        Armature* a = map_bones ? anim_object_armature(s, r->object) : NULL;
        if (a && r->bone < a->bone_count) a->bones[r->bone].select = on;
    }
}

// The active channel of a kind: its row, -1.
static int active_row(const AnimChannels* ch, const Scene* s, int kind) {
    for (int i = 0; i < ch->row_count; i++) {
        const AnimRow* r = &ch->rows[i];
        if (r->kind != kind) continue;
        if (kind == AROW_CURVE && r->curve == ch->active_curve) return i;
        if (kind == AROW_BONE && anim_row_key(r) == ch->active_group) return i;
        if (kind == AROW_OBJECT && r->object == s->active) return i;
    }
    return -1;
}

bool anim_channels_click(AnimChannels* ch, Scene* s, int row, int mode, bool map_bones, bool object_mode) {
    if (row < 0 || row >= ch->row_count) return false;
    AnimRow* r = &ch->rows[row];
    if (r->kind == AROW_SUMMARY) return false;
    if (mode == ACH_SELECT_CHILDREN && r->kind != AROW_BONE) return false; // Blender: groups only
    int active = active_row(ch, s, r->kind);
    if (mode == ACH_SELECT_RANGE && active < 0) mode = ACH_SELECT_INVERT; // no active channel: a single toggle
    if (r->kind == AROW_OBJECT) {
        if (!object_mode || r->object < 0) return false; // the scene's row selects nothing
        Object* o = &s->objects[r->object];
        if (mode == ACH_SELECT_INVERT) {
            o->selected = !o->selected;
        } else if (mode == ACH_SELECT_RANGE) {
            int a = active < row ? active : row, b = active < row ? row : active;
            for (int i = a; i <= b; i++)
                if (ch->rows[i].kind == AROW_OBJECT && ch->rows[i].object >= 0) s->objects[ch->rows[i].object].selected = true;
        } else {
            anim_channels_deselect(ch);
            scene_deselect_all(s);
            o->selected = true;
        }
        if (o->selected && mode != ACH_SELECT_RANGE) s->active = r->object;
        return true;
    }
    bool now;
    if (mode == ACH_SELECT_INVERT) {
        now = !anim_row_selected(ch, s, r);
        set_row_selected(ch, s, r, now, map_bones);
    } else if (mode == ACH_SELECT_RANGE) {
        anim_channels_deselect(ch);
        int a = active < row ? active : row, b = active < row ? row : active;
        for (int i = a; i <= b; i++)
            if (ch->rows[i].kind == r->kind) set_row_selected(ch, s, &ch->rows[i], true, map_bones);
        return true; // the active channel stays (as the Outliner)
    } else {
        anim_channels_deselect(ch);
        if (r->kind == AROW_BONE && map_bones) {
            Armature* a = anim_object_armature(s, r->object);
            if (a) armature_select_all(a, 1, false);
        }
        if (mode == ACH_SELECT_CHILDREN)
            for (int c = r->first; c < r->first + r->count; c++) ch->refs[c].curve->select = true;
        set_row_selected(ch, s, r, true, map_bones);
        now = true;
    }
    if (r->kind == AROW_CURVE) {
        if (now) ch->active_curve = r->curve;
    } else if (r->kind == AROW_BONE) {
        ch->active_group = now ? anim_row_key(r) : -1;
        Armature* a = map_bones ? anim_object_armature(s, r->object) : NULL;
        if (a && now) a->active = r->bone;
    }
    return true;
}

void anim_channels_select_keys(AnimChannels* ch, Scene* s, int row, bool extend) {
    (void)s;
    if (row < 0 || row >= ch->row_count) return;
    const AnimRow* r = &ch->rows[row];
    if (!extend)
        for (int c = 0; c < ch->ref_count; c++) fcurve_select_all(ch->refs[c].curve, false);
    for (int c = r->first; c < r->first + r->count; c++) {
        fcurve_select_all(ch->refs[c].curve, true);
        ch->refs[c].curve->select = true;
    }
}

void anim_channels_select_all(AnimChannels* ch, int action) {
    if (action == 0 || action == 1) {
        for (int c = 0; c < ch->ref_count; c++) ch->refs[c].curve->select = action == 0;
        ch->group_sel_count = 0;
        if (action == 0)
            for (int i = 0; i < ch->row_count; i++)
                if (ch->rows[i].kind == AROW_BONE) key_set(ch->group_sel, &ch->group_sel_count, anim_row_key(&ch->rows[i]), true);
        return;
    }
    for (int c = 0; c < ch->ref_count; c++) ch->refs[c].curve->select = !ch->refs[c].curve->select;
    for (int i = 0; i < ch->row_count; i++)
        if (ch->rows[i].kind == AROW_BONE) {
            int key = anim_row_key(&ch->rows[i]);
            key_set(ch->group_sel, &ch->group_sel_count, key, !key_in(ch->group_sel, ch->group_sel_count, key));
        }
}

void anim_channels_select_rows(AnimChannels* ch, int r0, int r1, int mode) {
    if (mode == 0) anim_channels_deselect(ch);
    if (r0 > r1) {
        int t = r0;
        r0 = r1;
        r1 = t;
    }
    if (r0 < 0) r0 = 0;
    for (int i = r0; i <= r1 && i < ch->row_count; i++) {
        AnimRow* r = &ch->rows[i];
        if (r->kind == AROW_CURVE) r->curve->select = mode != 2;
        else if (r->kind == AROW_BONE) key_set(ch->group_sel, &ch->group_sel_count, anim_row_key(r), mode != 2);
    }
}

int anim_channels_hide(AnimChannels* ch, bool unselected) {
    int n = 0;
    for (int c = 0; c < ch->ref_count; c++) {
        FCurve* cu = ch->refs[c].curve;
        if (cu->hide || cu->select == unselected) continue;
        cu->hide = true;
        cu->select = false;
        n++;
    }
    if (unselected) // the selected ones are made visible
        for (int c = 0; c < ch->ref_count; c++) {
            FCurve* cu = ch->refs[c].curve;
            if (cu->select && cu->hide) {
                cu->hide = false;
                n++;
            }
        }
    return n;
}

int anim_channels_reveal(AnimChannels* ch, bool select) {
    int n = 0;
    for (int c = 0; c < ch->ref_count; c++) {
        FCurve* cu = ch->refs[c].curve;
        if (!cu->hide) continue;
        cu->hide = false;
        cu->select = select;
        n++;
    }
    return n;
}

int anim_channels_delete(AnimChannels* ch, Scene* s) {
    (void)s;
    // Mark what goes first (removing moves the curves in memory), then remove from each action back to front.
    int n = 0;
    for (int c = 0; c < ch->ref_count; c++) {
        const AnimCurveRef* r = &ch->refs[c];
        bool group = r->bone >= 0 && key_in(ch->group_sel, ch->group_sel_count, r->object * 4096 + r->bone + 1);
        if (r->curve->select || group) r->curve->channel = -1 - r->curve->channel; // marked
    }
    for (int c = 0; c < ch->ref_count; c++) {
        Action* a = ch->refs[c].action;
        if (!a) continue;
        bool touched = false;
        for (int k = a->curve_count - 1; k >= 0; k--)
            if (a->curves[k].channel < 0) {
                action_remove_curve(a, k);
                touched = true;
                n++;
            }
        if (touched) action_touch(a);
        for (int d = c + 1; d < ch->ref_count; d++) // the same action seen again: already done
            if (ch->refs[d].action == a) ch->refs[d].action = NULL;
    }
    ch->row_count = ch->ref_count = 0;
    ch->group_sel_count = 0;
    ch->active_curve = NULL;
    return n;
}
