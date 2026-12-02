#include "anim.h"
#include "animprop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animgraph.h"
#include "armature.h"
#include "armature_mirror.h"
#include "channel_set.h"
#include "nla.h"
#include "rigphys.h"

#define NCH 10 // transform channels: loc xyz, rot xyz, scale xyz, rot w
#define ROT_BITS ((1u << CH_ROT_X) | (1u << CH_ROT_Y) | (1u << CH_ROT_Z) | (1u << CH_ROT_W))

static int channel_group(int ch) {
    if (ch <= CH_LOC_Z) return KEY_LOC;
    if (ch <= CH_ROT_Z || ch == CH_ROT_W) return KEY_ROT;
    if (ch <= CH_SCALE_Z) return KEY_SCALE;
    return 0;
}

// ---------------------------------------------------------------------------
// Actions of the scene
// ---------------------------------------------------------------------------

Action* scene_action(Scene* s, int index) {
    return index >= 0 && index < s->action_cap && s->actions[index].used ? &s->actions[index] : NULL;
}

const Action* scene_action_c(const Scene* s, int index) {
    return index >= 0 && index < s->action_cap && s->actions[index].used ? &s->actions[index] : NULL;
}

int scene_find_action(const Scene* s, const char* name) {
    for (int i = 0; i < s->action_cap; i++)
        if (s->actions[i].used && strcmp(s->actions[i].name, name) == 0) return i;
    return -1;
}

// "name", else "name.NNN" with the lowest free number (a copy of "Walk.001" is "Walk.002").
static void unique_action_name(const Scene* s, const char* base, char* out, int except) {
    char stem[TL_ACTION_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", base && base[0] ? base : "Action");
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9')
        stem[len - 4] = '\0';
    snprintf(out, TL_ACTION_NAME_LEN, "%s", base && base[0] ? base : "Action");
    for (int n = 1; n < 100000; n++) {
        int f = scene_find_action(s, out);
        if (f < 0 || f == except) return;
        snprintf(out, TL_ACTION_NAME_LEN, "%s.%03d", stem, n);
    }
}

static int alloc_action_slot(Scene* s) {
    for (int i = 0; i < s->action_cap; i++)
        if (!s->actions[i].used) return i;
    int cap = s->action_cap ? s->action_cap * 2 : 16;
    Action* a = realloc(s->actions, sizeof *a * (size_t)cap);
    if (!a) return -1;
    memset(a + s->action_cap, 0, sizeof *a * (size_t)(cap - s->action_cap));
    s->actions = a;
    int slot = s->action_cap;
    s->action_cap = cap;
    return slot;
}

int scene_add_action(Scene* s, const char* name) {
    int slot = alloc_action_slot(s);
    if (slot < 0) return -1;
    char unique[TL_ACTION_NAME_LEN];
    unique_action_name(s, name, unique, -1);
    action_init(&s->actions[slot], unique);
    return slot;
}

int scene_copy_action(Scene* s, int src) {
    if (!scene_action(s, src)) return -1;
    int slot = alloc_action_slot(s);
    if (slot < 0) return -1;
    char unique[TL_ACTION_NAME_LEN];
    unique_action_name(s, s->actions[src].name, unique, -1);
    if (!action_copy(&s->actions[slot], &s->actions[src])) return -1;
    memcpy(s->actions[slot].name, unique, sizeof unique);
    return slot;
}

void scene_rename_action(Scene* s, int index, const char* name) {
    Action* a = scene_action(s, index);
    if (!a) return;
    char unique[TL_ACTION_NAME_LEN];
    unique_action_name(s, name, unique, index);
    memcpy(a->name, unique, sizeof unique);
}

void scene_remove_action(Scene* s, int index) {
    Action* a = scene_action(s, index);
    if (!a) return;
    action_free(a);
    for (int i = 0; i < s->object_count; i++)
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
            if (s->objects[i].layer_action[l] == index) s->objects[i].layer_action[l] = -1;
    if (s->scene_anim_action == index) s->scene_anim_action = -1; // the scene's own curves (animprop.h)
    animgraph_forget_action(s, index);
    nla_action_removed(s, index);
}

int scene_action_users(const Scene* s, int index) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++)
        for (int l = 0; l < s->layer_count; l++) n += s->objects[i].layer_action[l] == index ? 1 : 0;
    n += nla_action_users(s, index);
    n += s->scene_anim_action == index ? 1 : 0;
    return n + animgraph_action_users(s, index);
}

Action* anim_object_action(Scene* s, int object, int layer, bool create) {
    if (object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count) return NULL;
    Object* o = &s->objects[object];
    Action* a = scene_action(s, o->layer_action[layer]);
    if (a || !create) return a;
    char name[TL_ACTION_NAME_LEN];
    if (layer == 0) snprintf(name, sizeof name, "%.50sAction", o->name);
    else snprintf(name, sizeof name, "%.30s.%.30s", o->name, s->layers[layer].name);
    int slot = scene_add_action(s, name);
    if (slot < 0) return NULL;
    s->objects[object].layer_action[layer] = slot;
    return &s->actions[slot];
}

Armature* anim_object_armature(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_ARMATURE || o->armature < 0 || o->armature >= s->armature_cap || !s->armatures[o->armature].used)
        return NULL;
    return &s->armatures[o->armature];
}

// ---------------------------------------------------------------------------
// Layers
// ---------------------------------------------------------------------------

static void layer_defaults(AnimLayer* l, const char* name, int mode) {
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name);
    l->weight = 1.0f;
    l->mode = mode;
    l->rot_mode = LAYER_ROT_COMPONENT;
    l->scale_mode = LAYER_SCALE_MULTIPLY;
    fcurve_init(&l->weight_curve, "", CH_PROP, "weight");
}

void anim_layers_free(Scene* s) {
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) fcurve_free(&s->layers[l].weight_curve);
}

void anim_layers_reset(Scene* s) {
    anim_layers_free(s);
    layer_defaults(&s->layers[0], "BaseAnimation", LAYER_OVERRIDE);
    s->layers[0].color[0] = 0.55f;
    s->layers[0].color[1] = 0.55f;
    s->layers[0].color[2] = 0.55f;
    s->layer_count = 1;
    s->layer_active = 0;
}

bool anim_layers_copy(AnimLayer* dst, const AnimLayer* src, int count) {
    bool ok = true;
    for (int l = 0; l < count; l++) {
        dst[l] = src[l];
        if (!fcurve_copy(&dst[l].weight_curve, &src[l].weight_curve)) ok = false;
    }
    return ok;
}

int anim_layer_add(Scene* s, const char* name, int mode) {
    if (s->layer_count >= TL_MAX_ANIM_LAYERS) return -1;
    int l = s->layer_count++;
    char unique[TL_LAYER_NAME_LEN];
    snprintf(unique, sizeof unique, "%s", name && name[0] ? name : "AnimLayer1");
    for (int n = 1; n < 1000; n++) { // AnimLayer1, AnimLayer2... (Maya)
        bool taken = false;
        for (int k = 0; k < l && !taken; k++) taken = strcmp(s->layers[k].name, unique) == 0;
        if (!taken) break;
        if (name && name[0]) snprintf(unique, sizeof unique, "%.50s%d", name, n + 1);
        else snprintf(unique, sizeof unique, "AnimLayer%d", n + 1);
    }
    layer_defaults(&s->layers[l], unique, mode);
    // A color per layer (Maya colors them), cycling through soft hues.
    static const float HUES[8][3] = { { 0.85f, 0.45f, 0.30f }, { 0.35f, 0.65f, 0.90f }, { 0.55f, 0.80f, 0.35f },
                                      { 0.85f, 0.70f, 0.25f }, { 0.75f, 0.45f, 0.85f }, { 0.35f, 0.80f, 0.75f },
                                      { 0.90f, 0.45f, 0.60f }, { 0.60f, 0.60f, 0.95f } };
    memcpy(s->layers[l].color, HUES[(l - 1) & 7], sizeof s->layers[l].color);
    for (int i = 0; i < s->object_count; i++) s->objects[i].layer_action[l] = -1;
    s->layer_active = l;
    return l;
}

void anim_layer_remove(Scene* s, int layer) {
    if (layer <= 0 || layer >= s->layer_count) return;
    for (int i = 0; i < s->object_count; i++) {
        int a = s->objects[i].layer_action[layer];
        s->objects[i].layer_action[layer] = -1;
        if (a >= 0 && scene_action_users(s, a) == 0) scene_remove_action(s, a);
    }
    fcurve_free(&s->layers[layer].weight_curve);
    memmove(&s->layers[layer], &s->layers[layer + 1], sizeof s->layers[0] * (size_t)(s->layer_count - layer - 1));
    for (int i = 0; i < s->object_count; i++) {
        int* la = s->objects[i].layer_action;
        memmove(&la[layer], &la[layer + 1], sizeof la[0] * (size_t)(TL_MAX_ANIM_LAYERS - layer - 1));
        la[TL_MAX_ANIM_LAYERS - 1] = -1;
    }
    s->layer_count--;
    memset(&s->layers[s->layer_count], 0, sizeof s->layers[0]);
    if (s->layer_active >= s->layer_count) s->layer_active = s->layer_count - 1;
    else if (s->layer_active > layer) s->layer_active--;
}

void anim_layer_move(Scene* s, int layer, int dir) {
    int j = layer + dir;
    if (layer <= 0 || layer >= s->layer_count || j <= 0 || j >= s->layer_count) return;
    AnimLayer t = s->layers[layer];
    s->layers[layer] = s->layers[j];
    s->layers[j] = t;
    for (int i = 0; i < s->object_count; i++) {
        int* la = s->objects[i].layer_action;
        int x = la[layer];
        la[layer] = la[j];
        la[j] = x;
    }
    if (s->layer_active == layer) s->layer_active = j;
    else if (s->layer_active == j) s->layer_active = layer;
}

float anim_layer_weight(const Scene* s, int layer, float frame) {
    if (layer <= 0) return 1.0f;
    const AnimLayer* l = &s->layers[layer];
    float w = l->weight_curve.count ? fcurve_eval(&l->weight_curve, frame) : l->weight;
    return clampf(w, 0.0f, 1.0f);
}

bool anim_layer_enabled(const Scene* s, int layer) {
    if (layer == 0) return true;
    if (layer < 0 || layer >= s->layer_count || s->layers[layer].mute) return false;
    for (int l = 1; l < s->layer_count; l++)
        if (s->layers[l].solo) return s->layers[layer].solo;
    return true;
}

bool anim_layer_key_weight(Scene* s, int layer, float frame) {
    if (layer <= 0 || layer >= s->layer_count) return false;
    AnimLayer* l = &s->layers[layer];
    return fcurve_insert(&l->weight_curve, frame, clampf(l->weight, 0.0f, 1.0f)) >= 0;
}

bool anim_layer_has_member(const Scene* s, int layer, int object) {
    return object >= 0 && object < s->object_count && layer >= 0 && layer < s->layer_count &&
           scene_action_c(s, s->objects[object].layer_action[layer]) != NULL;
}

int anim_layer_add_selected(Scene* s, int layer) {
    if (layer < 0 || layer >= s->layer_count) return 0;
    int n = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && !anim_layer_has_member(s, layer, i) && anim_object_action(s, i, layer, true)) n++;
    return n;
}

int anim_layer_remove_selected(Scene* s, int layer) {
    if (layer <= 0 || layer >= s->layer_count) return 0;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected || !anim_layer_has_member(s, layer, i)) continue;
        int a = s->objects[i].layer_action[layer];
        s->objects[i].layer_action[layer] = -1;
        if (scene_action_users(s, a) == 0) scene_remove_action(s, a);
        n++;
    }
    return n;
}

// ---------------------------------------------------------------------------
// Evaluation: the layer stack of one target (the object, or a bone)
// ---------------------------------------------------------------------------

typedef struct LayerEval {
    int layer;
    float w;
    const AnimLayer* L;
} LayerEval;

// Layers that take part at frame, bottom to top, below `limit` (exclusive).
static int effective_layers(const Scene* s, float frame, int limit, LayerEval* out) {
    int n = 0;
    if (limit > s->layer_count) limit = s->layer_count;
    for (int l = 0; l < limit; l++) {
        if (!anim_layer_enabled(s, l)) continue;
        float w = anim_layer_weight(s, l, frame);
        if (l > 0 && w <= 0.0f) continue;
        out[n].layer = l;
        out[n].w = w;
        out[n].L = &s->layers[l];
        n++;
    }
    return n;
}

typedef NlaAcc Acc; // v[NCH] and the mask of the channels animated so far (the NLA stack, then the layers)

static float default_value(int ch) { return anim_channel_default(ch); }

// One layer onto the accumulated values. lv/lmask: the layer's curve values for this target.
static void acc_apply(Acc* a, const float* lv, uint16_t lmask, const LayerEval* le, bool is_bone) {
    if (!lmask) return;
    bool base = le->layer == 0;
    const AnimLayer* L = le->L;
    float w = le->w;
    // A channel first animated above the base starts from its rest value, not from the static one: offsets on an
    // unkeyed base would otherwise pile up frame after frame.
    for (int ch = 0; ch < NCH; ch++) {
        if (!(lmask & (1u << ch)) || (a->mask & (1u << ch)) || base) continue;
        if (is_bone && (ROT_BITS & (1u << ch))) continue; // the rotation is handled as a whole below
        a->v[ch] = default_value(ch);
    }
    if (is_bone && (lmask & ROT_BITS) && !(a->mask & ROT_BITS) && !base) {
        a->v[CH_ROT_W] = 1.0f;
        a->v[CH_ROT_X] = a->v[CH_ROT_Y] = a->v[CH_ROT_Z] = 0.0f;
    }
    for (int ch = 0; ch < NCH; ch++) {
        if (!(lmask & (1u << ch))) continue;
        if (is_bone && (ROT_BITS & (1u << ch))) continue;
        float v = lv[ch], cur = a->v[ch];
        if (base) {
            a->v[ch] = v;
            continue;
        }
        bool scale = ch >= CH_SCALE_X && ch <= CH_SCALE_Z;
        switch (L->mode) {
        case LAYER_ADDITIVE:
            a->v[ch] = scale && L->scale_mode == LAYER_SCALE_MULTIPLY ? cur * (1.0f + (v - 1.0f) * w) : cur + v * w;
            break;
        case LAYER_OVERRIDE: a->v[ch] = cur + (v - cur) * w; break;
        default: a->v[ch] = default_value(ch) + (v - default_value(ch)) * w; break;
        }
    }
    if (is_bone && (lmask & ROT_BITS)) {
        // The layer's quaternion: its curves, the missing components neutral for the mode.
        static const int RC[4] = { CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
        float q[4], cur[4] = { a->v[CH_ROT_W], a->v[CH_ROT_X], a->v[CH_ROT_Y], a->v[CH_ROT_Z] };
        bool quat_mode = !base && L->rot_mode == LAYER_ROT_QUATERNION;
        for (int k = 0; k < 4; k++) {
            bool has = lmask & (1u << RC[k]);
            if (has) q[k] = lv[RC[k]];
            else if (quat_mode) q[k] = k == 0 ? 1.0f : 0.0f;
            else if (!base && L->mode == LAYER_ADDITIVE) q[k] = 0.0f;
            else q[k] = cur[k];
        }
        float out[4];
        if (base) {
            memcpy(out, q, sizeof out);
        } else if (quat_mode) {
            float cn[4], qn[4], id[4] = { 1, 0, 0, 0 };
            memcpy(cn, cur, sizeof cn);
            memcpy(qn, q, sizeof qn);
            quat_normalize(cn);
            quat_normalize(qn);
            if (L->mode == LAYER_ADDITIVE) {
                float qw[4];
                quat_pow(qn, w, qw);
                quat_mul(cn, qw, out);
            } else {
                quat_slerp(L->mode == LAYER_OVERRIDE ? cn : id, qn, w, out);
            }
        } else {
            for (int k = 0; k < 4; k++) {
                bool has = lmask & (1u << RC[k]);
                if (!has) {
                    out[k] = cur[k];
                    continue;
                }
                float d = k == 0 ? 1.0f : 0.0f;
                if (L->mode == LAYER_ADDITIVE) out[k] = cur[k] + q[k] * w;
                else if (L->mode == LAYER_OVERRIDE) out[k] = cur[k] + (q[k] - cur[k]) * w;
                else out[k] = d + (q[k] - d) * w;
            }
        }
        for (int k = 0; k < 4; k++) a->v[RC[k]] = out[k];
    }
    a->mask |= lmask;
}

static void statics_object(const Object* o, float* v) {
    v[0] = o->loc.x;
    v[1] = o->loc.y;
    v[2] = o->loc.z;
    v[3] = o->rot.x;
    v[4] = o->rot.y;
    v[5] = o->rot.z;
    v[6] = o->scale.x;
    v[7] = o->scale.y;
    v[8] = o->scale.z;
    v[9] = 1.0f;
}

static void statics_bone(const Bone* b, float* v) {
    v[0] = b->loc.x;
    v[1] = b->loc.y;
    v[2] = b->loc.z;
    v[3] = b->quat[1];
    v[4] = b->quat[2];
    v[5] = b->quat[3];
    v[6] = b->scale.x;
    v[7] = b->scale.y;
    v[8] = b->scale.z;
    v[9] = b->quat[0];
}

static float curve_value(const Scene* s, const FCurve* c, float frame) {
    return s->anim_stepped ? fcurve_eval_stepped(c, frame) : fcurve_eval(c, frame);
}

// The stack of one target (bone name, "" for the object) through the layers below limit. force_layer/force_ch:
// that layer's curve of that channel reads force_value instead (the keying solve), as if it existed.
static Acc eval_target(const Scene* s, int object, const char* bone, const float* statics, bool is_bone, float frame,
                       int limit, int force_layer, int force_ch, float force_value) {
    Acc a;
    memcpy(a.v, statics, sizeof a.v);
    a.mask = 0;
    nla_eval_target(s, object, bone, is_bone, frame, a.v, &a.mask); // the NLA stack sits below the layers (nla.h)
    LayerEval le[TL_MAX_ANIM_LAYERS];
    int n = effective_layers(s, frame, limit, le);
    for (int i = 0; i < n; i++) {
        const Action* act = scene_action_c(s, s->objects[object].layer_action[le[i].layer]);
        float lv[NCH];
        uint16_t lmask = 0;
        if (act)
            for (int ch = 0; ch < NCH; ch++) {
                const FCurve* c = action_find_curve_c(act, bone, ch, NULL);
                if (!c || c->mute || c->count == 0) continue;
                lv[ch] = curve_value(s, c, frame);
                lmask |= (uint16_t)(1u << ch);
            }
        if (le[i].layer == force_layer && force_ch >= 0) {
            lv[force_ch] = force_value;
            lmask |= (uint16_t)(1u << force_ch);
        }
        acc_apply(&a, lv, lmask, &le[i], is_bone);
    }
    return a;
}

// --- Fast path for the whole object: every curve of every layer once, bones found through a name hash ------------

typedef struct EvalScratch {
    Acc* acc;
    float (*lv)[NCH];
    uint16_t* lmask;
    int* touched;
    int cap;
    int* hash;  // bone index + 1, 0 = empty
    int hash_cap;
} EvalScratch;

static EvalScratch g_scratch;

static bool scratch_reserve(int targets, int bones) {
    EvalScratch* e = &g_scratch;
    if (targets > e->cap) {
        int cap = targets * 2;
        Acc* acc = realloc(e->acc, sizeof *acc * (size_t)cap);
        if (acc) e->acc = acc;
        float(*lv)[NCH] = realloc(e->lv, sizeof *lv * (size_t)cap);
        if (lv) e->lv = lv;
        uint16_t* lm = realloc(e->lmask, sizeof *lm * (size_t)cap);
        if (lm) e->lmask = lm;
        int* t = realloc(e->touched, sizeof *t * (size_t)cap);
        if (t) e->touched = t;
        if (!acc || !lv || !lm || !t) return false;
        e->cap = cap;
    }
    int need = 16;
    while (need < bones * 2) need *= 2;
    if (need > e->hash_cap) {
        int* h = realloc(e->hash, sizeof *h * (size_t)need);
        if (!h) return false;
        e->hash = h;
        e->hash_cap = need;
    }
    return true;
}

static uint32_t name_hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static void hash_bones(const Armature* a, int size) {
    memset(g_scratch.hash, 0, sizeof g_scratch.hash[0] * (size_t)size);
    for (int b = 0; b < a->bone_count; b++) {
        uint32_t i = name_hash(a->bones[b].name) & (uint32_t)(size - 1);
        while (g_scratch.hash[i]) i = (i + 1) & (uint32_t)(size - 1);
        g_scratch.hash[i] = b + 1;
    }
}

static int find_bone_hashed(const Armature* a, const char* name, int size) {
    uint32_t i = name_hash(name) & (uint32_t)(size - 1);
    while (g_scratch.hash[i]) {
        int b = g_scratch.hash[i] - 1;
        if (strcmp(a->bones[b].name, name) == 0) return b;
        i = (i + 1) & (uint32_t)(size - 1);
    }
    return -1;
}

typedef struct NlaFind {
    const Armature* arm;
    int hsize;
} NlaFind;

static int nla_find_target(void* user, const char* bone) {
    const NlaFind* f = user;
    if (!bone[0]) return 0;
    if (!f->arm) return -1;
    int b = find_bone_hashed(f->arm, bone, f->hsize);
    return b < 0 ? -1 : 1 + b;
}

// The keyed properties of one action (rig.h): constraint influences "con<i>", Armature weights "con<i>.w<j>" and
// custom properties, of the object and of its bones, and the B-Bone pose values. Other names (AnimGraph parameters)
// are read where they are used. The values come through the whole stack (anim_prop_value).
static void apply_prop_curves(Scene* s, int object, Armature* arm, int hsize, const Action* act, float frame) {
    for (int c = 0; c < act->curve_count; c++) {
        const FCurve* cu = &act->curves[c];
        if (cu->channel != CH_PROP || cu->count == 0) continue;
        if (cu->bone[0] && (!arm || find_bone_hashed(arm, cu->bone, hsize) < 0)) continue;
        float* p = rig_channel_ptr(s, object, cu->bone, CH_PROP, cu->prop);
        if (!p) {
            // Any other animatable property of the object (animprop.h: its data, modifiers, materials...)
            AnimPropRef r;
            if (!cu->bone[0] && animprop_resolve(s, object, cu->prop, &r))
                animprop_set(s, &r, anim_prop_value(s, object, "", cu->prop, frame, animprop_get(&r)));
            else if (!(cu->bone[0] && bbone_prop_index(cu->prop) >= 0) && rig_prop_resolve(s, object, cu->bone, cu->prop, &r))
                animprop_set(s, &r, anim_prop_value(s, object, cu->bone, cu->prop, frame, animprop_get(&r))); // rig.h: hide, mute...
            continue;
        }
        float v = anim_prop_value(s, object, cu->bone, cu->prop, frame, *p);
        int pi = rig_prop_name_reserved(cu->prop) ? -1 : rig_prop_find(s, object, cu->bone, cu->prop);
        float lo = 0.0f, hi = 1.0f;
        if (pi >= 0) *p = rig_prop_clamp(&s->rig.props[pi], v);
        else if (rig_channel_range(s, object, cu->bone, cu->prop, &lo, &hi)) *p = clampf(v, lo, hi); // shape keys
        else *p = clampf(v, 0.0f, 1.0f);
    }
    // Keyed B-Bone pose values: properties "bbone_curveinx"... of a bone.
    for (int c = 0; c < act->curve_count; c++) {
        const FCurve* cu = &act->curves[c];
        if (cu->channel != CH_PROP || !cu->bone[0] || cu->count == 0) continue;
        int k = bbone_prop_index(cu->prop), b = k >= 0 && arm ? find_bone_hashed(arm, cu->bone, hsize) : -1;
        if (b < 0) continue;
        float* dst = bbone_curve_value(&arm->bones[b].bbone_pose, k);
        *dst = anim_prop_value(s, object, cu->bone, cu->prop, frame, *dst);
    }
}

void anim_evaluate_object(Scene* s, int object, float frame) {
    Object* o = &s->objects[object];
    LayerEval le[TL_MAX_ANIM_LAYERS];
    int n = effective_layers(s, frame, s->layer_count, le);
    bool nla = nla_object_has(s, object);
    bool any = nla;
    for (int i = 0; i < n && !any; i++) {
        const Action* act = scene_action_c(s, o->layer_action[le[i].layer]);
        any = act && act->curve_count > 0;
    }
    if (!any) return;
    Armature* arm = anim_object_armature(s, object);
    int nb = arm ? arm->bone_count : 0, targets = 1 + nb;
    if (!scratch_reserve(targets, nb)) return;
    int hsize = 16;
    while (hsize < nb * 2) hsize *= 2;
    if (arm) hash_bones(arm, hsize);
    EvalScratch* e = &g_scratch;
    statics_object(o, e->acc[0].v);
    e->acc[0].mask = 0;
    for (int b = 0; b < nb; b++) {
        statics_bone(&arm->bones[b], e->acc[1 + b].v);
        e->acc[1 + b].mask = 0;
    }
    memset(e->lmask, 0, sizeof e->lmask[0] * (size_t)targets);
    if (nla) { // the NLA stack first: the layers go on top of it (nla.h)
        NlaFind nf = { arm, hsize };
        nla_eval_object(s, object, frame, e->acc, targets, nla_find_target, &nf);
    }
    for (int i = 0; i < n; i++) {
        const Action* act = scene_action_c(s, o->layer_action[le[i].layer]);
        if (!act) continue;
        int touched = 0;
        for (int c = 0; c < act->curve_count; c++) {
            const FCurve* cu = &act->curves[c];
            if (cu->channel >= NCH || cu->mute || cu->count == 0) continue;
            int t = 0;
            if (cu->bone[0]) {
                if (!arm) continue;
                int b = find_bone_hashed(arm, cu->bone, hsize);
                if (b < 0) continue;
                t = 1 + b;
            }
            if (!e->lmask[t]) e->touched[touched++] = t;
            e->lv[t][cu->channel] = curve_value(s, cu, frame);
            e->lmask[t] |= (uint16_t)(1u << cu->channel);
        }
        for (int k = 0; k < touched; k++) {
            int t = e->touched[k];
            acc_apply(&e->acc[t], e->lv[t], e->lmask[t], &le[i], t > 0);
            e->lmask[t] = 0;
        }
    }
    // Write back what the layers animate.
    Acc* a0 = &e->acc[0];
    for (int ch = 0; ch < 9; ch++) {
        if (!(a0->mask & (1u << ch))) continue;
        float v = a0->v[ch];
        if (ch < 3) v3_set(&o->loc, ch, v);
        else if (ch < 6) v3_set(&o->rot, ch - 3, v);
        else v3_set(&o->scale, ch - 6, v);
    }
    for (int b = 0; b < nb; b++) {
        Acc* a = &e->acc[1 + b];
        if (!a->mask) continue;
        Bone* bone = &arm->bones[b];
        for (int ch = 0; ch < NCH; ch++) {
            if (!(a->mask & (1u << ch))) continue;
            float v = a->v[ch];
            if (ch < 3) v3_set(&bone->loc, ch, v);
            else if (ch < 6) bone->quat[ch - 2] = v;
            else if (ch < 9) v3_set(&bone->scale, ch - 6, v);
            else bone->quat[0] = v;
        }
    }
    for (int i = 0; i < n; i++) {
        const Action* act = scene_action_c(s, o->layer_action[le[i].layer]);
        if (act) apply_prop_curves(s, object, arm, hsize, act, frame);
    }
    if (nla) {
        NlaPlay plays[64];
        int np = nla_playing(s, object, frame, plays, 64);
        for (int i = 0; i < np; i++) apply_prop_curves(s, object, arm, hsize, plays[i].action, frame);
    }
}

void anim_evaluate_scene(Scene* s, float frame) {
    for (int i = 0; i < s->object_count; i++) anim_evaluate_object(s, i, frame);
    animgraph_evaluate_scene(s, frame);
    bonesim_bake_muted_rest(s); // a muted Bake to Keys shows the Animated (rigphys.h)
    animprop_evaluate_scene(s, frame); // the scene's own curves (render settings, World)
    rig_evaluate(s); // drivers, constraints and the parent matrices of this frame
    animprop_flush(s); // modifiers touched, visibility recomputed after animated properties changed
    storm_update_lamps(s, frame); // the storm's lamps: where the lightning is and how bright (storm.h)
}

float anim_prop_value(const Scene* s, int object, const char* bone, const char* prop, float frame, float fallback) {
    if (object < 0 || object >= s->object_count) return fallback;
    LayerEval le[TL_MAX_ANIM_LAYERS];
    int n = effective_layers(s, frame, s->layer_count, le);
    float v = fallback;
    nla_prop_value(s, object, bone ? bone : "", prop, frame, &v); // the NLA stack below the layers
    for (int i = 0; i < n; i++) {
        const Action* act = scene_action_c(s, s->objects[object].layer_action[le[i].layer]);
        const FCurve* c = act ? action_find_curve_c(act, bone ? bone : "", CH_PROP, prop) : NULL;
        if (!c || c->mute || c->count == 0) continue;
        float x = curve_value(s, c, frame);
        if (le[i].layer == 0) v = x;
        else if (le[i].L->mode == LAYER_ADDITIVE) v += x * le[i].w;
        else if (le[i].L->mode == LAYER_OVERRIDE) v += (x - v) * le[i].w;
        else v = x * le[i].w;
    }
    return v;
}

void anim_target_values(const Scene* s, int object, int bone, float frame, float out[10]) {
    if (object < 0 || object >= s->object_count) return;
    const Object* o = &s->objects[object];
    const Armature* arm = NULL;
    if (bone >= 0) {
        arm = o->type == OBJ_ARMATURE && o->armature >= 0 && o->armature < s->armature_cap ? &s->armatures[o->armature] : NULL;
        if (!arm || bone >= arm->bone_count) return;
    }
    float statics[NCH];
    if (arm) statics_bone(&arm->bones[bone], statics);
    else statics_object(o, statics);
    Acc a = eval_target(s, object, arm ? arm->bones[bone].name : "", statics, arm != NULL, frame, s->layer_count, -1, -1, 0.0f);
    memcpy(out, a.v, sizeof a.v);
}

bool anim_target_neighbor_keys(const Scene* s, int object, int bone, float frame, float* prev, float* next) {
    if (object < 0 || object >= s->object_count) return false;
    const Object* o = &s->objects[object];
    const char* name = "";
    if (bone >= 0) {
        const Armature* arm =
            o->type == OBJ_ARMATURE && o->armature >= 0 && o->armature < s->armature_cap ? &s->armatures[o->armature] : NULL;
        if (!arm || bone >= arm->bone_count) return false;
        name = arm->bones[bone].name;
    }
    bool hp = false, hn = false;
    for (int l = 0; l < s->layer_count; l++) {
        const Action* act = scene_action_c(s, o->layer_action[l]);
        if (!act) continue;
        for (int c = 0; c < act->curve_count; c++) {
            const FCurve* cu = &act->curves[c];
            if (cu->channel >= NCH || strcmp(cu->bone, name) != 0) continue;
            for (int k = 0; k < cu->count; k++) {
                float f = cu->keys[k].frame;
                if (f < frame - 0.5f && (!hp || f > *prev)) {
                    *prev = f;
                    hp = true;
                }
                if (f > frame + 0.5f && (!hn || f < *next)) {
                    *next = f;
                    hn = true;
                }
            }
        }
    }
    return hp && hn;
}

// ---------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------

static bool layer_keyable(const Scene* s, int layer) {
    return layer >= 0 && layer < s->layer_count && !s->layers[layer].lock;
}

// Value the layer's curve must hold at frame so the stack gives target: the stack is linear in that value for every
// channel kind but the quaternion rotations of a quaternion layer (solved apart), so two evaluations give it.
static bool solve_channel(const Scene* s, int object, const char* bone, const float* statics, bool is_bone, float frame,
                          int layer, int ch, float target, float* out) {
    Acc a0 = eval_target(s, object, bone, statics, is_bone, frame, s->layer_count, layer, ch, 0.0f);
    Acc a1 = eval_target(s, object, bone, statics, is_bone, frame, s->layer_count, layer, ch, 1.0f);
    float f0 = a0.v[ch], f1 = a1.v[ch];
    if (fabsf(f1 - f0) < 1e-9f) return false;
    *out = (target - f0) / (f1 - f0);
    return true;
}

static int key_target(Scene* s, int object, int bone_index, float frame, int channels, int layer, int flags, unsigned only) {
    if (object < 0 || object >= s->object_count) return 0;
    if (!layer_keyable(s, layer)) return -1;
    if (layer > 0 && anim_layer_weight(s, layer, frame) <= 0.0f) return -2;
    Object* o = &s->objects[object];
    Armature* arm = bone_index >= 0 ? anim_object_armature(s, object) : NULL;
    if (bone_index >= 0 && (!arm || bone_index >= arm->bone_count)) return 0;
    const char* bone = arm ? arm->bones[bone_index].name : "";
    float statics[NCH];
    if (arm) statics_bone(&arm->bones[bone_index], statics);
    else statics_object(o, statics);
    float target[NCH];
    memcpy(target, statics, sizeof target);
    Action* act = anim_object_action(s, object, layer, !(flags & (KEYF_AVAILABLE | KEYF_REPLACE)));
    if (!act) return 0;
    float values[NCH];
    uint16_t solved = 0;
    const AnimLayer* L = &s->layers[layer];
    bool quat_layer = arm && layer > 0 && L->rot_mode == LAYER_ROT_QUATERNION;
    for (int ch = 0; ch < NCH; ch++) {
        if (!(channel_group(ch) & channels) || !(only & (1u << ch))) continue; // only: single channels (the Channel Box)
        if (ch == CH_ROT_W && !arm) continue;
        if (quat_layer && (ROT_BITS & (1u << ch))) continue;
        if ((flags & KEYF_AVAILABLE) && !action_find_curve(act, bone, ch, NULL)) continue;
        if (solve_channel(s, object, bone, statics, arm != NULL, frame, layer, ch, target[ch], &values[ch]))
            solved |= (uint16_t)(1u << ch);
    }
    if (quat_layer && (channels & KEY_ROT)) {
        // Rotation of a quaternion layer: from the result below the layer to the target rotation.
        Acc below = eval_target(s, object, bone, statics, true, frame, layer, -1, -1, 0.0f);
        float qb[4] = { below.v[CH_ROT_W], below.v[CH_ROT_X], below.v[CH_ROT_Y], below.v[CH_ROT_Z] };
        float qt[4] = { target[CH_ROT_W], target[CH_ROT_X], target[CH_ROT_Y], target[CH_ROT_Z] };
        if (!(below.mask & ROT_BITS)) quat_identity(qb);
        quat_normalize(qb);
        quat_normalize(qt);
        float w = anim_layer_weight(s, layer, frame), v[4];
        if (L->mode == LAYER_ADDITIVE) { // qb * v^w = qt
            float inv[4], d[4];
            quat_conjugate(qb, inv);
            quat_mul(inv, qt, d);
            quat_pow(d, 1.0f / w, v);
        } else { // slerp(from, v, w) = qt
            float from[4], inv[4], d[4], dp[4];
            if (L->mode == LAYER_OVERRIDE) memcpy(from, qb, sizeof from);
            else quat_identity(from);
            quat_conjugate(from, inv);
            quat_mul(inv, qt, d);
            quat_pow(d, 1.0f / w, dp);
            quat_mul(from, dp, v);
        }
        // Keep the keyed quaternion on the side of the curve's previous value (smooth curves).
        const FCurve* cw = action_find_curve(act, bone, CH_ROT_W, NULL);
        if (cw && cw->count) {
            float prev[4] = { fcurve_eval(cw, frame), 0, 0, 0 };
            static const int RC[3] = { CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
            for (int k = 0; k < 3; k++) {
                const FCurve* c = action_find_curve(act, bone, RC[k], NULL);
                prev[k + 1] = c ? fcurve_eval(c, frame) : 0.0f;
            }
            if (prev[0] * v[0] + prev[1] * v[1] + prev[2] * v[2] + prev[3] * v[3] < 0.0f)
                for (int k = 0; k < 4; k++) v[k] = -v[k];
        }
        values[CH_ROT_W] = v[0];
        values[CH_ROT_X] = v[1];
        values[CH_ROT_Y] = v[2];
        values[CH_ROT_Z] = v[3];
        solved |= ROT_BITS;
    }
    int keyed = 0;
    for (int ch = 0; ch < NCH; ch++) {
        if (!(solved & (1u << ch))) continue;
        if (flags & KEYF_REPLACE) {
            const FCurve* rc = action_find_curve(act, bone, ch, NULL);
            if (!rc || fcurve_find_key(rc, frame) < 0) continue;
        }
        FCurve* c = action_ensure_curve(act, bone, ch, NULL);
        if (!c || c->lock) continue;
        if ((flags & KEYF_NEEDED) && c->count && fabsf(fcurve_eval(c, frame) - values[ch]) < 1e-6f) continue;
        if (fcurve_insert(c, frame, values[ch]) >= 0) keyed++;
    }
    if (keyed) action_touch(act);
    return keyed;
}

int anim_key_object(Scene* s, int object, float frame, int channels, int layer, int flags) {
    return key_target(s, object, -1, frame, channels, layer, flags, ~0u);
}

int anim_key_object_channels(Scene* s, int object, float frame, unsigned ch_mask, int layer, int flags) {
    int groups = 0;
    for (int ch = 0; ch < NCH; ch++)
        if (ch != CH_ROT_W && (ch_mask & (1u << ch))) groups |= channel_group(ch);
    if (!groups) return 0;
    return key_target(s, object, -1, frame, groups, layer, flags, ch_mask);
}

int anim_unkey_object_channels(Scene* s, int object, float frame, unsigned ch_mask, int layer) {
    if (object < 0 || object >= s->object_count || !layer_keyable(s, layer)) return 0;
    Action* act = anim_object_action(s, object, layer, false);
    if (!act) return 0;
    int n = 0;
    for (int c = 0; c < act->curve_count; c++) {
        FCurve* cu = &act->curves[c];
        if (cu->bone[0] || cu->channel == CH_PROP || cu->lock || !(ch_mask & (1u << cu->channel))) continue;
        int k = fcurve_find_key(cu, frame);
        if (k < 0) continue;
        fcurve_delete_key(cu, k);
        n++;
    }
    action_remove_empty_curves(act);
    action_touch(act);
    return n;
}

int anim_key_bone(Scene* s, int object, int bone, float frame, int channels, int layer, int flags) {
    if (bone < 0) return 0;
    return key_target(s, object, bone, frame, channels, layer, flags, ~0u);
}

int anim_key_prop(Scene* s, int object, const char* bone, const char* prop, float value, float frame, int layer) {
    if (!layer_keyable(s, layer)) return -1;
    Action* act = anim_object_action(s, object, layer, true);
    if (!act) return 0;
    FCurve* c = action_ensure_curve(act, bone ? bone : "", CH_PROP, prop);
    if (!c || c->lock) return 0;
    int r = fcurve_insert(c, frame, value) >= 0 ? 1 : 0;
    action_touch(act);
    return r;
}

static int unkey(Scene* s, int object, const char* bone, float frame, int layer) {
    if (!layer_keyable(s, layer)) return 0;
    Action* act = anim_object_action(s, object, layer, false);
    if (!act) return 0;
    int n = 0;
    for (int c = 0; c < act->curve_count; c++) {
        FCurve* cu = &act->curves[c];
        if (strcmp(cu->bone, bone) != 0 || cu->channel == CH_PROP || cu->lock) continue;
        int k = fcurve_find_key(cu, frame);
        if (k < 0) continue;
        fcurve_delete_key(cu, k);
        n++;
    }
    action_remove_empty_curves(act);
    action_touch(act);
    return n;
}

int anim_unkey_object(Scene* s, int object, float frame, int layer) {
    if (object < 0 || object >= s->object_count) return 0;
    return unkey(s, object, "", frame, layer);
}

int anim_unkey_bone(Scene* s, int object, int bone, float frame, int layer) {
    Armature* a = anim_object_armature(s, object);
    if (!a || bone < 0 || bone >= a->bone_count) return 0;
    return unkey(s, object, a->bones[bone].name, frame, layer);
}

int anim_target_channels(const Scene* s, int object, int layer, const char* bone, float frame, bool at_frame) {
    if (object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count) return 0;
    const Action* act = scene_action_c(s, s->objects[object].layer_action[layer]);
    if (!act) return 0;
    int mask = 0;
    for (int c = 0; c < act->curve_count; c++) {
        const FCurve* cu = &act->curves[c];
        if (cu->count == 0 || strcmp(cu->bone, bone ? bone : "") != 0) continue;
        if (at_frame && fcurve_find_key(cu, frame) < 0) continue;
        mask |= channel_group(cu->channel);
    }
    return mask;
}

bool anim_bones_keyed(const Scene* s, int object, int layer, float frame, uint8_t* keyed, int bone_count) {
    if (bone_count > 0) memset(keyed, 0, (size_t)bone_count);
    if (object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count) return false;
    const Armature* a = anim_object_armature((Scene*)s, object);
    const Action* act = scene_action_c(s, s->objects[object].layer_action[layer]);
    if (!a || !act) return a != NULL;
    for (int c = 0; c < act->curve_count; c++) {
        const FCurve* cu = &act->curves[c];
        if (cu->count == 0 || !cu->bone[0] || fcurve_find_key(cu, frame) < 0) continue;
        int b = armature_find_bone(a, cu->bone);
        if (b >= 0 && b < bone_count) keyed[b] = 1;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Layer operations: merge, extract
// ---------------------------------------------------------------------------

typedef struct FrameSet {
    float* f;
    int n, cap;
} FrameSet;

static void frames_add(FrameSet* fs, float f) {
    for (int i = 0; i < fs->n; i++)
        if (fabsf(fs->f[i] - f) < 0.01f) return;
    if (fs->n == fs->cap) {
        int cap = fs->cap ? fs->cap * 2 : 32;
        float* n = realloc(fs->f, sizeof *n * (size_t)cap);
        if (!n) return;
        fs->f = n;
        fs->cap = cap;
    }
    fs->f[fs->n++] = f;
}

static void frames_from_target(FrameSet* fs, const Action* act, const char* bone) {
    if (!act) return;
    for (int c = 0; c < act->curve_count; c++) {
        const FCurve* cu = &act->curves[c];
        if (cu->channel >= NCH || strcmp(cu->bone, bone) != 0) continue;
        for (int k = 0; k < cu->count; k++) frames_add(fs, cu->keys[k].frame);
    }
}

// Targets ("" and bone names) with transform curves in either action.
static bool target_listed(const Action* act, const char* bone) {
    if (!act) return false;
    for (int c = 0; c < act->curve_count; c++)
        if (act->curves[c].channel < NCH && strcmp(act->curves[c].bone, bone) == 0) return true;
    return false;
}

bool anim_layer_merge_down(Scene* s, int layer) {
    if (layer <= 0 || layer >= s->layer_count) return false;
    int below = layer - 1;
    if (s->layers[below].lock) return false;
    // Muting/soloing must not change what gets merged: evaluate the two layers as they would play.
    for (int i = 0; i < s->object_count; i++) {
        const Action* top = scene_action_c(s, s->objects[i].layer_action[layer]);
        if (!top || !top->curve_count) continue;
        const Action* low = scene_action_c(s, s->objects[i].layer_action[below]);
        Armature* arm = anim_object_armature(s, i);
        int nt = 1 + (arm ? arm->bone_count : 0);
        for (int t = 0; t < nt; t++) {
            const char* bone = t == 0 ? "" : arm->bones[t - 1].name;
            if (!target_listed(top, bone)) continue;
            FrameSet fs = { 0 };
            frames_from_target(&fs, top, bone);
            frames_from_target(&fs, low, bone);
            float statics[NCH];
            if (t == 0) statics_object(&s->objects[i], statics);
            else statics_bone(&arm->bones[t - 1], statics);
            // Results with the top layer, at every frame first (keying changes the curves).
            float* want = malloc(sizeof *want * NCH * (size_t)(fs.n ? fs.n : 1));
            if (!want) {
                free(fs.f);
                continue;
            }
            uint16_t mask = 0;
            for (int k = 0; k < fs.n; k++) {
                Acc a = eval_target(s, i, bone, statics, t > 0, fs.f[k], layer + 1, -1, -1, 0.0f);
                memcpy(&want[k * NCH], a.v, sizeof a.v);
                mask |= a.mask;
            }
            // Key the lower layer so the stack without the top layer gives those results.
            int saved_mute = s->layers[layer].mute;
            s->layers[layer].mute = true;
            for (int k = 0; k < fs.n; k++) {
                float st[NCH];
                memcpy(st, &want[k * NCH], sizeof st);
                // The solve reads the target from the statics: set them to the wanted result.
                if (t == 0) {
                    Object* o = &s->objects[i];
                    o->loc = v3(st[0], st[1], st[2]);
                    o->rot = v3(st[3], st[4], st[5]);
                    o->scale = v3(st[6], st[7], st[8]);
                    key_target(s, i, -1, fs.f[k], KEY_ALL, below, 0, ~0u);
                } else {
                    Bone* b = &arm->bones[t - 1];
                    b->loc = v3(st[0], st[1], st[2]);
                    b->quat[0] = st[9];
                    b->quat[1] = st[3];
                    b->quat[2] = st[4];
                    b->quat[3] = st[5];
                    b->scale = v3(st[6], st[7], st[8]);
                    key_target(s, i, t - 1, fs.f[k], KEY_ALL, below, 0, ~0u);
                }
            }
            s->layers[layer].mute = saved_mute;
            (void)mask;
            free(want);
            free(fs.f);
        }
    }
    anim_layer_remove(s, layer);
    if (s->layer_active >= s->layer_count) s->layer_active = s->layer_count - 1;
    return true;
}

int anim_layer_extract(Scene* s, int layer, int posed) {
    if (layer < 0 || layer >= s->layer_count || s->layer_count >= TL_MAX_ANIM_LAYERS) return -1;
    AnimLayer src = s->layers[layer];
    char name[TL_LAYER_NAME_LEN];
    snprintf(name, sizeof name, "%.50s_extract", src.name);
    int nl = anim_layer_add(s, name, layer == 0 ? LAYER_OVERRIDE : src.mode);
    if (nl < 0) return -1;
    if (layer > 0) {
        s->layers[nl].weight = src.weight;
        s->layers[nl].rot_mode = src.rot_mode;
        s->layers[nl].scale_mode = src.scale_mode;
    }
    // Every curve of the chosen targets moves to the new layer's action.
    int moved = 0;
    for (int i = 0; i < s->object_count; i++) {
        bool obj_sel = posed < 0 && s->objects[i].selected;
        if (!(obj_sel || i == posed)) continue;
        Action* from = anim_object_action(s, i, layer, false);
        if (!from) continue;
        Armature* arm = anim_object_armature(s, i);
        Action* to = anim_object_action(s, i, nl, true);
        if (!to) continue;
        for (int c = from->curve_count - 1; c >= 0; c--) {
            FCurve* cu = &from->curves[c];
            bool take;
            if (i == posed && arm) {
                int b = armature_find_bone(arm, cu->bone);
                take = b >= 0 && arm->bones[b].select;
            } else {
                take = true;
            }
            if (!take) continue;
            FCurve* d = action_ensure_curve(to, cu->bone, cu->channel, cu->prop);
            if (!d) continue;
            fcurve_free(d);
            FCurve keep = *cu;
            *d = keep;           // takes the key array
            cu->keys = NULL;
            cu->count = cu->cap = 0;
            action_remove_curve(from, c);
            moved++;
        }
    }
    if (!moved) {
        anim_layer_remove(s, nl);
        s->layer_active = layer;
        return -1;
    }
    return nl;
}

// ---------------------------------------------------------------------------
// Keys of many curves
// ---------------------------------------------------------------------------

AnimFilter anim_filter_timeline(const Scene* s) {
    AnimFilter f = { true, s->layer_active, false, -1 };
    return f;
}

void anim_each_curve(Scene* s, const AnimFilter* f, AnimCurveFn fn, void* user) {
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (f->object >= 0 && i != f->object) continue;
        if (f->object < 0 && f->selected_only && !o->selected) continue;
        Armature* arm = anim_object_armature(s, i);
        bool any_sel = arm && !f->all_bones && armature_selected_count(arm) > 0;
        for (int l = 0; l < s->layer_count; l++) {
            if (f->layer >= 0 && l != f->layer) continue;
            Action* act = scene_action(s, o->layer_action[l]);
            if (!act) continue;
            for (int c = 0; c < act->curve_count; c++) {
                FCurve* cu = &act->curves[c];
                if (f->shape_keys && (cu->channel != CH_PROP || cu->bone[0] || strncmp(cu->prop, "key_blocks[", 11) != 0)) continue;
                int bone = -1;
                if (cu->bone[0]) {
                    if (!arm) continue;
                    bone = armature_find_bone(arm, cu->bone);
                    if (bone < 0) continue;
                    if (any_sel && !arm->bones[bone].select) continue;
                }
                if (f->set && !channel_set_has_curve(f->set, o->name, cu)) continue;
                AnimCurveRef r = { i, l, bone, act, cu };
                fn(s, &r, user);
            }
        }
    }
    // The scene's own curves (animprop.h: render settings, the World), shown as Blender shows the Scene and the World
    // whatever is selected; on the base layer
    Action* sa = scene_action(s, s->scene_anim_action);
    if (sa && f->object < 0 && !f->shape_keys && !f->set && (f->layer < 0 || f->layer == 0))
        for (int c = 0; c < sa->curve_count; c++) {
            AnimCurveRef r = { TL_OWNER_SCENE, 0, -1, sa, &sa->curves[c] };
            fn(s, &r, user);
        }
}

typedef struct KeyOp {
    int action;
    float a, b;
    bool extend, hit;
    int count;
    int ia, ib;
} KeyOp;

static void sel_all_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    for (int k = 0; k < r->curve->count; k++) {
        BezKey* key = &r->curve->keys[k];
        if (op->action == 0) key->select = KEY_SEL;
        else if (op->action == 1) key->select = 0;
        else key->select = (key->select & KEY_SEL) ? 0 : KEY_SEL;
    }
}

void anim_keys_select_all(Scene* s, const AnimFilter* f, int action) {
    KeyOp op = { action };
    anim_each_curve(s, f, sel_all_fn, &op);
}

static void sel_at_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    for (int k = 0; k < r->curve->count; k++) {
        BezKey* key = &r->curve->keys[k];
        bool in = key->frame >= op->a - 0.5f && key->frame <= op->b + 0.5f;
        if (in) {
            key->select = KEY_SEL;
            op->hit = true;
        } else if (!op->extend) {
            key->select = 0;
        }
    }
}

bool anim_keys_select_at(Scene* s, const AnimFilter* f, float frame, bool extend) {
    if (!extend) { // keys hidden by the filter lose their selection too (as Blender's deselect on click)
        AnimFilter all = *f;
        all.selected_only = false;
        all.all_bones = true;
        anim_keys_select_all(s, &all, 1);
    }
    KeyOp op = { 0, frame, frame, true, false };
    anim_each_curve(s, f, sel_at_fn, &op);
    return op.hit;
}

void anim_keys_select_range(Scene* s, const AnimFilter* f, float f0, float f1, bool extend) {
    if (f0 > f1) {
        float t = f0;
        f0 = f1;
        f1 = t;
    }
    KeyOp op = { 0, f0 + 0.5f, f1 - 0.5f, extend, false };
    anim_each_curve(s, f, sel_at_fn, &op);
}

// Keys in [a, b]: action 0 makes them the selection, 1 adds them, 2 deselects them.
static void box_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    const KeyOp* op = u;
    for (int k = 0; k < r->curve->count; k++) {
        BezKey* key = &r->curve->keys[k];
        bool in = key->frame >= op->a && key->frame <= op->b;
        if (op->action == 0) key->select = in ? KEY_SEL : 0;
        else if (in) key->select = op->action == 1 ? KEY_SEL : 0;
    }
}

void anim_keys_box(Scene* s, const AnimFilter* f, float f0, float f1, int mode) {
    KeyOp op = { mode, fminf(f0, f1), fmaxf(f0, f1), false, false };
    anim_each_curve(s, f, box_fn, &op);
}

void anim_keys_select_side(Scene* s, const AnimFilter* f, float frame, bool right, bool extend) {
    // Blender's action.select_leftright: the current frame belongs to both sides (within 0.1 of a frame).
    KeyOp op = { extend ? 1 : 0, right ? frame - 0.1f : -1e30f, right ? 1e30f : frame + 0.1f, false, false };
    anim_each_curve(s, f, box_fn, &op);
}

static void move_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    FCurve* c = r->curve;
    if (c->lock) return;
    bool any = false;
    for (int k = 0; k < c->count; k++) {
        BezKey* key = &c->keys[k];
        if (!(key->select & KEY_SEL)) continue;
        key->frame += op->a;
        key->lx += op->a;
        key->rx += op->a;
        any = true;
    }
    if (!any) return;
    // Moved keys go last so a key landing on an unselected one replaces it (fcurve_sort keeps the later one).
    BezKey* tmp = malloc(sizeof *tmp * (size_t)c->count);
    if (tmp) {
        int m = 0;
        for (int k = 0; k < c->count; k++)
            if (!(c->keys[k].select & KEY_SEL)) tmp[m++] = c->keys[k];
        for (int k = 0; k < c->count; k++)
            if (c->keys[k].select & KEY_SEL) tmp[m++] = c->keys[k];
        memcpy(c->keys, tmp, sizeof tmp[0] * (size_t)m);
        free(tmp);
    }
    fcurve_sort_keep(c); // a drag passes over the keys on its way; what stays on one frame merges when it ends
    action_touch(r->action);
}

void anim_keys_move_selected(Scene* s, const AnimFilter* f, float delta) {
    KeyOp op = { 0, delta };
    anim_each_curve(s, f, move_fn, &op);
}

static void scale_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    FCurve* c = r->curve;
    if (c->lock) return;
    bool any = false;
    for (int k = 0; k < c->count; k++) {
        BezKey* key = &c->keys[k];
        if (!(key->select & KEY_SEL)) continue;
        float nf = op->a + (key->frame - op->a) * op->b;
        if (op->extend) nf = roundf(nf); // whole frames, as the Dope Sheet snaps
        float lx = key->lx - key->frame, rx = key->rx - key->frame;
        if (op->b < 0.0f) { // mirrored: the handles swap sides
            float ly = key->ly, ry = key->ry;
            key->lx = nf - rx;
            key->rx = nf - lx;
            key->ly = ry;
            key->ry = ly;
        } else {
            key->lx = nf + lx * op->b;
            key->rx = nf + rx * op->b;
        }
        key->frame = nf;
        any = true;
    }
    if (any) {
        fcurve_sort(c);
        action_touch(r->action);
    }
}

void anim_keys_scale_selected(Scene* s, const AnimFilter* f, float pivot, float factor) {
    KeyOp op = { 0, pivot, factor, true };
    anim_each_curve(s, f, scale_fn, &op);
}

void anim_keys_mirror_selected(Scene* s, const AnimFilter* f, float pivot) {
    KeyOp op = { 0, pivot, -1.0f, true };
    anim_each_curve(s, f, scale_fn, &op);
}

static void dup_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    FCurve* c = r->curve;
    if (c->lock) return;
    int n = c->count, sel = 0;
    for (int k = 0; k < n; k++) sel += (c->keys[k].select & KEY_SEL) != 0;
    if (!sel) return;
    if (n + sel > c->cap) {
        BezKey* nk = realloc(c->keys, sizeof *nk * (size_t)(n + sel));
        if (!nk) return;
        c->keys = nk;
        c->cap = n + sel;
    }
    // Each copy right after its original: with no offset the curve keeps both on one frame until the move that
    // follows (Blender's duplicate_move; anim_keys_merge_doubles joins what stays on one frame)
    for (int k = n - 1, w = n + sel - 1; k >= 0; k--) {
        BezKey key = c->keys[k];
        if (key.select & KEY_SEL) {
            BezKey copy = key;
            copy.frame += op->a;
            copy.lx += op->a;
            copy.rx += op->a;
            copy.select = KEY_SEL;
            c->keys[w--] = copy;
            key.select = 0;
            op->count++;
        }
        c->keys[w--] = key;
    }
    c->count = n + sel;
    if (op->a != 0.0f) fcurve_sort(c);
    action_touch(r->action);
}

int anim_keys_duplicate_selected(Scene* s, const AnimFilter* f, float offset) {
    KeyOp op = { 0, offset };
    anim_each_curve(s, f, dup_fn, &op);
    return op.count;
}

static void merge_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    (void)u;
    int n = r->curve->count;
    fcurve_sort(r->curve); // keys on one frame join, the later one (the moved copy) wins
    if (r->curve->count != n) action_touch(r->action);
}

void anim_keys_merge_doubles(Scene* s, const AnimFilter* f) { anim_each_curve(s, f, merge_fn, NULL); }

static void del_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    if (r->curve->lock) return;
    int n = fcurve_delete_selected(r->curve);
    if (n) action_touch(r->action);
    op->count += n;
}

int anim_keys_delete_selected(Scene* s, const AnimFilter* f) {
    KeyOp op = { 0 };
    anim_each_curve(s, f, del_fn, &op);
    // Curves left empty go away (Blender deletes them too).
    for (int i = 0; i < s->action_cap; i++)
        if (s->actions[i].used) action_remove_empty_curves(&s->actions[i]);
    return op.count;
}

static void set_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    if (r->curve->lock || !fcurve_has_selected(r->curve)) return;
    switch (op->action) {
    case 0: fcurve_set_interp_selected(r->curve, op->ia); break;
    case 1: fcurve_set_easing_selected(r->curve, op->ia); break;
    case 2: fcurve_set_handles_selected(r->curve, op->ia); break;
    case 3: fcurve_set_key_type_selected(r->curve, op->ia); break;
    case 4: fcurve_snap_frames_selected(r->curve); break;
    case 5: op->count += fcurve_clean(r->curve, op->a, true); break;
    case 6: fcurve_smooth(r->curve, op->a); break;
    case 7: op->count += fcurve_decimate(r->curve, op->a); break;
    case 8: op->count += fcurve_euler_filter(r->curve); break;
    case 9: fcurve_tween_selected(r->curve, op->a); break;
    }
    action_touch(r->action);
}

void anim_keys_set_interp_selected(Scene* s, const AnimFilter* f, int v) {
    KeyOp op = { 0 };
    op.ia = v;
    anim_each_curve(s, f, set_fn, &op);
}
void anim_keys_set_easing_selected(Scene* s, const AnimFilter* f, int v) {
    KeyOp op = { 1 };
    op.ia = v;
    anim_each_curve(s, f, set_fn, &op);
}
void anim_keys_set_handles_selected(Scene* s, const AnimFilter* f, int v) {
    KeyOp op = { 2 };
    op.ia = v;
    anim_each_curve(s, f, set_fn, &op);
}
void anim_keys_set_type_selected(Scene* s, const AnimFilter* f, int v) {
    KeyOp op = { 3 };
    op.ia = v;
    anim_each_curve(s, f, set_fn, &op);
}
void anim_keys_snap_selected(Scene* s, const AnimFilter* f) {
    KeyOp op = { 4 };
    anim_each_curve(s, f, set_fn, &op);
}
int anim_keys_clean(Scene* s, const AnimFilter* f, float threshold) {
    KeyOp op = { 5, threshold };
    anim_each_curve(s, f, set_fn, &op);
    return op.count;
}
void anim_keys_smooth(Scene* s, const AnimFilter* f, float factor) {
    KeyOp op = { 6, factor };
    anim_each_curve(s, f, set_fn, &op);
}
int anim_keys_decimate(Scene* s, const AnimFilter* f, float ratio) {
    KeyOp op = { 7, ratio };
    anim_each_curve(s, f, set_fn, &op);
    return op.count;
}
int anim_keys_euler_filter(Scene* s, const AnimFilter* f) {
    KeyOp op = { 8 };
    anim_each_curve(s, f, set_fn, &op);
    return op.count;
}
void anim_keys_tween(Scene* s, const AnimFilter* f, float factor) {
    KeyOp op = { 9, factor };
    anim_each_curve(s, f, set_fn, &op);
}

typedef struct ExtrapOp {
    int pre, post;
    bool selected_only;
} ExtrapOp;

static void extrap_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    ExtrapOp* op = u;
    if (op->selected_only && !r->curve->select && !fcurve_has_selected(r->curve)) return;
    if (op->pre >= 0) r->curve->pre = (uint8_t)op->pre;
    if (op->post >= 0) r->curve->post = (uint8_t)op->post;
    fcurve_handles_recalc(r->curve);
    action_touch(r->action);
}

void anim_curves_set_extrapolation(Scene* s, const AnimFilter* f, int pre, int post, bool selected_curves_only) {
    ExtrapOp op = { pre, post, selected_curves_only };
    anim_each_curve(s, f, extrap_fn, &op);
}

static void count_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    for (int k = 0; k < r->curve->count; k++) *(int*)u += (r->curve->keys[k].select & KEY_SEL) ? 1 : 0;
}

int anim_keys_selected_count(Scene* s, const AnimFilter* f) {
    int n = 0;
    anim_each_curve(s, f, count_fn, &n);
    return n;
}

static void any_at_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    KeyOp* op = u;
    if (!op->hit && fcurve_find_key(r->curve, op->a) >= 0) op->hit = true;
}

bool anim_keys_any_at(Scene* s, const AnimFilter* f, float frame) {
    KeyOp op = { 0, frame };
    anim_each_curve(s, f, any_at_fn, &op);
    return op.hit;
}

typedef struct AdjOp {
    float frame, best;
    int dir;
    bool found;
} AdjOp;

static void adj_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    AdjOp* c = u;
    for (int k = 0; k < r->curve->count; k++) {
        float f = r->curve->keys[k].frame;
        bool ok = c->dir > 0 ? f > c->frame + 0.5f : f < c->frame - 0.5f;
        if (!ok) continue;
        if (!c->found || (c->dir > 0 ? f < c->best : f > c->best)) c->best = f;
        c->found = true;
    }
}

bool anim_adjacent_key(Scene* s, const AnimFilter* f, float frame, int dir, float* out) {
    AdjOp c = { frame, 0.0f, dir, false };
    anim_each_curve(s, f, adj_fn, &c);
    if (c.found) *out = c.best;
    return c.found;
}

// ---------------------------------------------------------------------------
// Clipboard
// ---------------------------------------------------------------------------

typedef struct ClipCurve {
    char bone[TL_CURVE_BONE_LEN];
    char prop[TL_CURVE_PROP_LEN];
    int channel;
    BezKey* keys;
    int count;
} ClipCurve;

static struct {
    ClipCurve* curves;
    int count, cap;
    float first;
} g_clip;

void anim_clipboard_free(void) {
    for (int i = 0; i < g_clip.count; i++) free(g_clip.curves[i].keys);
    free(g_clip.curves);
    memset(&g_clip, 0, sizeof g_clip);
}

bool anim_clipboard_empty(void) { return g_clip.count == 0; }

static void copy_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    int* n = u;
    const FCurve* c = r->curve;
    int sel = 0;
    for (int k = 0; k < c->count; k++) sel += (c->keys[k].select & KEY_SEL) ? 1 : 0;
    if (!sel) return;
    if (g_clip.count == g_clip.cap) {
        int cap = g_clip.cap ? g_clip.cap * 2 : 16;
        ClipCurve* nc = realloc(g_clip.curves, sizeof *nc * (size_t)cap);
        if (!nc) return;
        g_clip.curves = nc;
        g_clip.cap = cap;
    }
    ClipCurve* cc = &g_clip.curves[g_clip.count];
    memset(cc, 0, sizeof *cc);
    cc->keys = malloc(sizeof *cc->keys * (size_t)sel);
    if (!cc->keys) return;
    snprintf(cc->bone, sizeof cc->bone, "%s", c->bone);
    snprintf(cc->prop, sizeof cc->prop, "%s", c->prop);
    cc->channel = c->channel;
    for (int k = 0; k < c->count; k++)
        if (c->keys[k].select & KEY_SEL) {
            cc->keys[cc->count++] = c->keys[k];
            if (*n == 0 || c->keys[k].frame < g_clip.first) g_clip.first = c->keys[k].frame;
            (*n)++;
        }
    g_clip.count++;
}

int anim_keys_copy(Scene* s, const AnimFilter* f) {
    anim_clipboard_free();
    int n = 0;
    anim_each_curve(s, f, copy_fn, &n);
    return n;
}

void anim_mirror_bone_values(vec3* loc, float quat[4]) {
    if (loc) loc->x = -loc->x;
    if (quat) {
        quat[2] = -quat[2];
        quat[3] = -quat[3];
    }
}

// Sign of a channel's value on the mirrored side (location x, quaternion y and z; Euler y and z of objects).
static float mirror_sign(int ch, bool bone) {
    if (ch == CH_LOC_X) return -1.0f;
    if (bone && (ch == CH_ROT_Y || ch == CH_ROT_Z)) return -1.0f;
    if (!bone && (ch == CH_ROT_Y || ch == CH_ROT_Z)) return -1.0f;
    return 1.0f;
}

int anim_keys_paste(Scene* s, const AnimFilter* f, float frame, bool flipped) {
    if (!g_clip.count) return 0;
    int pasted = 0, layer = s->layer_active;
    if (!layer_keyable(s, layer)) return 0;
    float offset = frame - g_clip.first;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (f->object >= 0 ? i != f->object : (f->selected_only && !o->selected)) continue;
        Armature* arm = anim_object_armature(s, i);
        bool any_sel = arm && armature_selected_count(arm) > 0;
        Action* act = NULL;
        for (int c = 0; c < g_clip.count; c++) {
            const ClipCurve* cc = &g_clip.curves[c];
            char bone[TL_CURVE_BONE_LEN];
            snprintf(bone, sizeof bone, "%s", cc->bone);
            if (bone[0]) {
                if (!arm) continue;
                if (flipped) bone_mirror_name(cc->bone, bone, sizeof bone);
                int b = armature_find_bone(arm, bone);
                if (b < 0) continue;
                // With bones selected, only those receive keys (flipped: also the mirrors of the selected ones).
                int src = armature_find_bone(arm, cc->bone);
                bool allowed = !any_sel || arm->bones[b].select || (flipped && src >= 0 && arm->bones[src].select);
                if (!allowed) continue;
            }
            if (!act) act = anim_object_action(s, i, layer, true);
            if (!act) break;
            FCurve* dst = action_ensure_curve(act, bone, cc->channel, cc->prop);
            if (!dst || dst->lock) continue;
            float sign = flipped && cc->channel < NCH ? mirror_sign(cc->channel, bone[0] != 0) : 1.0f;
            if (flipped && cc->channel == CH_PROP && bone[0] && bbone_prop_flips(cc->prop)) sign = -1.0f;
            for (int k = 0; k < cc->count; k++) {
                BezKey key = cc->keys[k];
                int at = fcurve_insert_ex(dst, key.frame + offset, key.value * sign, key.interp, key.type);
                if (at < 0) continue;
                BezKey* d = &dst->keys[at];
                d->easing = key.easing;
                d->hl = key.hl;
                d->hr = key.hr;
                d->lx = key.lx + offset;
                d->rx = key.rx + offset;
                d->ly = key.ly * sign;
                d->ry = key.ry * sign;
                d->back = key.back;
                d->amplitude = key.amplitude;
                d->period = key.period;
                pasted++;
            }
            fcurve_handles_recalc(dst);
            action_touch(act);
        }
    }
    return pasted;
}

// ---------------------------------------------------------------------------
// Bake
// ---------------------------------------------------------------------------

int anim_bake(Scene* s, int object, int start, int end, int step, int layer, bool selected_bones, bool clear_constraints) {
    if (object < 0 || object >= s->object_count || !layer_keyable(s, layer) || end < start) return 0;
    if (step < 1) step = 1;
    Armature* arm = anim_object_armature(s, object);
    int nb = arm ? arm->bone_count : 0, frames = (end - start) / step + 1;
    // Record first (keying changes the curves the later frames read), then key.
    float* rec = malloc(sizeof *rec * NCH * (size_t)(1 + nb) * (size_t)frames);
    if (!rec) return 0;
    for (int fi = 0; fi < frames; fi++) {
        float f = (float)(start + fi * step);
        anim_evaluate_scene(s, f);
        scene_update_world(s);
        float* r = &rec[(size_t)fi * NCH * (size_t)(1 + nb)];
        statics_object(&s->objects[object], r);
        if (arm) {
            Armature tmp; // the constrained (visual) pose as channels
            if (armature_copy(&tmp, arm)) {
                armature_apply_visual(&tmp, false);
                for (int b = 0; b < nb; b++) statics_bone(&tmp.bones[b], &r[(1 + b) * NCH]);
                armature_free(&tmp);
            } else {
                for (int b = 0; b < nb; b++) statics_bone(&arm->bones[b], &r[(1 + b) * NCH]);
            }
        }
    }
    // The graph and the constraints no longer drive what got baked.
    s->objects[object].anim_graph_on = false;
    for (int fi = 0; fi < frames; fi++) {
        float f = (float)(start + fi * step);
        const float* r = &rec[(size_t)fi * NCH * (size_t)(1 + nb)];
        Object* o = &s->objects[object];
        o->loc = v3(r[0], r[1], r[2]);
        o->rot = v3(r[3], r[4], r[5]);
        o->scale = v3(r[6], r[7], r[8]);
        key_target(s, object, -1, f, KEY_ALL, layer, 0, ~0u);
        for (int b = 0; b < nb; b++) {
            Bone* bone = &arm->bones[b];
            if (selected_bones && !bone->select) continue;
            const float* v = &r[(1 + b) * NCH];
            bone->loc = v3(v[0], v[1], v[2]);
            bone->quat[0] = v[9];
            bone->quat[1] = v[3];
            bone->quat[2] = v[4];
            bone->quat[3] = v[5];
            bone->scale = v3(v[6], v[7], v[8]);
            key_target(s, object, b, f, KEY_ALL, layer, 0, ~0u);
        }
    }
    if (arm && clear_constraints)
        for (int b = 0; b < nb; b++)
            if (!selected_bones || arm->bones[b].select) arm->bones[b].con_count = 0;
    free(rec);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return frames;
}

// --- The timeline's settings in an undo step -------------------------------------------------------------------------
void scene_time_capture(SceneTimeState* out, const Scene* s) {
    *out = (SceneTimeState){ s->frame_start, s->frame_end, s->fps, s->use_preview, s->preview_start, s->preview_end };
}

void scene_time_restore(Scene* s, const SceneTimeState* st) {
    s->frame_start = st->frame_start;
    s->frame_end = st->frame_end;
    s->fps = st->fps;
    s->use_preview = st->use_preview;
    s->preview_start = st->preview_start;
    s->preview_end = st->preview_end;
}
