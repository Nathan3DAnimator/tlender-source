// The Bone Simulation tab's core (rigphys.h): what each bone simulates, copying its physics to other bones (and to the X
// mirror), and the layers over the simulation: Bake to Keys into an override layer and Undo Bake. No UI.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "rigphys_internal.h"
#include "sim.h"
#include "tasks.h"

// --- Kinds -----------------------------------------------------------------------------------------------------------------

int bonesim_kind(const Bone* b) {
    if (!b->dyn.enabled) return b->dyn.collider ? BSK_COLLIDER : BSK_NONE;
    switch (b->dyn.mode) {
    case BSIM_JIGGLE: return BSK_JIGGLE;
    case BSIM_HANG: return BSK_HANG;
    default: return BSK_CHAIN;
    }
}

int bonesim_kind_presets(int kind, int* out, int cap) {
    static const int JIGGLE[] = { DYN_PRESET_JIGGLE_FAT, DYN_PRESET_JIGGLE_BELLY, DYN_PRESET_JIGGLE_BREAST, DYN_PRESET_JIGGLE_FIRM };
    static const int CHAIN[] = { DYN_PRESET_SOFT, DYN_PRESET_TAIL, DYN_PRESET_HAIR, DYN_PRESET_ROPE, DYN_PRESET_EARS,
                                 DYN_PRESET_ANTENNA, DYN_PRESET_CAPE, DYN_PRESET_CHAIN };
    static const int HANG[] = { DYN_PRESET_EARRING, DYN_PRESET_BAG, DYN_PRESET_PENDANT };
    const int* p = NULL;
    int n = 0;
    if (kind == BSK_JIGGLE) p = JIGGLE, n = (int)(sizeof JIGGLE / sizeof *JIGGLE);
    else if (kind == BSK_CHAIN) p = CHAIN, n = (int)(sizeof CHAIN / sizeof *CHAIN);
    else if (kind == BSK_HANG) p = HANG, n = (int)(sizeof HANG / sizeof *HANG);
    if (n > cap) n = cap;
    for (int i = 0; i < n; i++) out[i] = p[i];
    return n;
}

void bonesim_set_kind(Bone* b, int kind) {
    if (kind == bonesim_kind(b)) return;
    BoneDynamics* d = &b->dyn;
    if (kind == BSK_NONE || kind == BSK_COLLIDER) {
        d->enabled = false;
        d->collider = kind == BSK_COLLIDER;
        if (d->collider && d->radius <= 0) d->radius = 0.1f * (b->length > 0 ? b->length : v3_len(v3_sub(b->tail, b->head)));
        return;
    }
    int presets[16];
    if (bonesim_kind_presets(kind, presets, 16) < 1) return;
    bone_dynamics_preset(d, presets[0], b->length > 0 ? b->length : v3_len(v3_sub(b->tail, b->head)));
    d->enabled = true;
    d->collider = false;
}

const char* bonesim_kind_name(int k) {
    static const char* const n[BSK_COUNT] = { N_("Nenhuma"), N_("Mola (jiggle)"), N_("Cadeia dinâmica"), N_("Pendurado"),
                                              N_("Só colisor") };
    return k >= 0 && k < BSK_COUNT ? n[k] : "?";
}

// --- Copy and paste --------------------------------------------------------------------------------------------------------

void bonesim_copy(const Bone* b, int what, BoneSimClip* c) {
    memset(c, 0, sizeof *c);
    c->valid = true;
    c->what = what & BONESIM_COPY_ALL;
    c->dyn = b->dyn;
    c->tissue = b->tissue;
    snprintf(c->from, sizeof c->from, "%s", b->name);
}

void bonesim_paste(Bone* b, const BoneSimClip* c, bool mirrored) {
    if (!c || !c->valid) return;
    if (c->what & BONESIM_COPY_DYN) {
        float influence = b->dyn.influence; // of the animation (keyed per bone), not of the material
        b->dyn = c->dyn;
        b->dyn.influence = influence;
    }
    if (c->what & BONESIM_COPY_TISSUE) {
        float activation = b->tissue.activation; // keyed per bone too
        b->tissue = c->tissue;
        b->tissue.activation = activation;
        if (mirrored) b->tissue.side = -b->tissue.side; // around the bone's Y: +X <-> -X
    }
}

int bonesim_copy_to_selected(Armature* a, int src, int what, bool mirrors) {
    if (!a || src < 0 || src >= a->bone_count) return 0;
    BoneSimClip c;
    bonesim_copy(&a->bones[src], what, &c);
    // the targets first: pasting onto a mirror must not change what the next selected bone reads
    bool* hit = calloc((size_t)a->bone_count + 1, sizeof *hit);
    bool* mir = calloc((size_t)a->bone_count + 1, sizeof *mir);
    if (!hit || !mir) {
        free(hit), free(mir);
        return 0;
    }
    for (int b = 0; b < a->bone_count; b++) {
        if (b == src || !a->bones[b].select) continue;
        hit[b] = true;
    }
    if (mirrors) {
        for (int b = 0; b < a->bone_count; b++) {
            if (!(hit[b] || b == src)) continue;
            int m = armature_mirror_bone(a, b);
            if (m >= 0 && m != b && m != src && !hit[m]) hit[m] = mir[m] = true;
        }
    }
    int n = 0;
    for (int b = 0; b < a->bone_count; b++)
        if (hit[b]) {
            // a bone on the other side of the source is mirrored (its own mirror pair or a selected bone over there)
            bool other_side = mir[b] || armature_mirror_bone(a, b) == src;
            bonesim_paste(&a->bones[b], &c, other_side);
            n++;
        }
    free(hit);
    free(mir);
    return n;
}

bool bonesim_copy_to_mirror(Armature* a, int src, int what) {
    if (!a || src < 0 || src >= a->bone_count) return false;
    int m = armature_mirror_bone(a, src);
    if (m < 0 || m == src) return false;
    BoneSimClip c;
    bonesim_copy(&a->bones[src], what, &c);
    bonesim_paste(&a->bones[m], &c, true);
    return true;
}

// --- Bake to keys ----------------------------------------------------------------------------------------------------------

static void eval_at(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

int bonesim_bake_layer(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return -1;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    if (!a || !a->dyn.baked_keys || !a->dyn.bake_layer[0]) return -1;
    for (int l = 1; l < s->layer_count; l++)
        if (strcmp(s->layers[l].name, a->dyn.bake_layer) == 0) return l;
    return -1;
}

float bonesim_baked_constraints(const Scene* s, int object, int bone, float frame) {
    if (object < 0 || object >= s->object_count) return 1.0f;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    if (!a || !a->dyn.baked_keys || bone < 0 || bone >= a->bone_count) return 1.0f;
    // the bones the bake keyed: the simulated ones and every bone below them (bonesim_bake_keys)
    bool keyed = false;
    for (int p = bone, guard = 0; p >= 0 && p < a->bone_count && guard <= a->bone_count && !keyed; p = a->bones[p].parent, guard++)
        keyed = a->bones[p].dyn.enabled;
    if (!keyed) return 1.0f;
    if (a->dyn.bake_layer[0] == '=') return 0.0f; // in the action: its keys are the pose after the constraints
    int l = bonesim_bake_layer(s, object);
    if (l <= 0 || !anim_layer_enabled(s, l)) return 1.0f;
    return 1.0f - anim_layer_weight(s, l, frame);
}

// The pose channels that put the bone at its pose on its parent's (loc kept on connected bones too: a jiggle moves
// the head), the quaternion on the side of prev.
static void channels_of_pose(const Armature* a, int b, const float prev[4], float out[10]) {
    mat4 rot;
    mat4 chan = armature_pose_to_local(a, b, a->bones[b].pose);
    vec3 loc, sc;
    mat4_decompose(chan, &loc, &rot, &sc);
    float q[4];
    quat_from_mat4(rot, q);
    quat_normalize(q);
    if (prev && q[0] * prev[0] + q[1] * prev[1] + q[2] * prev[2] + q[3] * prev[3] < 0)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    out[0] = loc.x, out[1] = loc.y, out[2] = loc.z;
    memcpy(out + 3, q, sizeof q);
    out[7] = sc.x, out[8] = sc.y, out[9] = sc.z;
}

bool bonesim_baked_in_action(const Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return false;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    return a && a->dyn.baked_keys && a->dyn.bake_layer[0] == '=';
}

int bonesim_bake_keys(Scene* s, int object, int task, char* err, int cap) {
    return bonesim_bake_keys_to(s, object, BONESIM_BAKE_LAYER, task, err, cap);
}

int bonesim_bake_keys_to(Scene* s, int object, int to, int task, char* err, int cap) {
    if (err && cap > 0) err[0] = 0;
    Armature* a = object >= 0 && object < s->object_count ? object_armature(s, &s->objects[object]) : NULL;
    if (!a || !rigphys_armature_active(s, object)) {
        if (err) snprintf(err, (size_t)cap, "%s", TR("Nenhum osso simulando nesta armature"));
        return 0;
    }
    if (to == BONESIM_BAKE_LAYER && s->layer_count >= TL_MAX_ANIM_LAYERS) {
        if (err) snprintf(err, (size_t)cap, "%s", TR("Camadas de animação cheias"));
        return 0;
    }
    int nb = a->bone_count;
    // the bones the simulation writes: the simulated ones and every bone below them
    bool* keyed = calloc((size_t)nb + 1, sizeof *keyed);
    int* order = malloc(sizeof *order * (size_t)(nb + 1));
    if (!keyed || !order) {
        free(keyed), free(order);
        if (err) snprintf(err, (size_t)cap, "%s", TR("Memória insuficiente."));
        return 0;
    }
    int nk = 0;
    for (int b = 0; b < nb; b++) {
        for (int p = b, guard = 0; p >= 0 && p < nb && guard <= nb; p = a->bones[p].parent, guard++)
            if (a->bones[p].dyn.enabled) keyed[b] = true;
    }
    // parents first (the channels of a bone are on its parent's output)
    for (int dep = 0; dep <= nb && nk < nb; dep++)
        for (int b = 0; b < nb; b++) {
            if (!keyed[b]) continue;
            int k = 0;
            for (int p = a->bones[b].parent; p >= 0 && p < nb && k <= nb; p = a->bones[p].parent) k++;
            if (k == dep) order[nk++] = b;
        }
    int saved = s->frame_current, start = s->frame_start, end = s->frame_end > start ? s->frame_end : start;
    int frames = end - start + 1;
    float* rec = malloc(sizeof *rec * 10 * (size_t)nk * (size_t)frames + 1);
    if (!rec || !nk) {
        free(keyed), free(order), free(rec);
        if (err) snprintf(err, (size_t)cap, "%s", nk ? TR("Memória insuficiente.") : TR("Nenhum osso simulando nesta armature"));
        return 0;
    }
    bool show = a->dyn.show_animated;
    int posing = sim_posing(); // baking from Pose Mode: the physics records, not the posed Animated
    a->dyn.show_animated = false;
    sim_set_posing(-1);
    rigphys_reset(s, object); // from the start: the same as playing from the first frame
    bool ok = true;
    for (int fi = 0; fi < frames && ok; fi++) {
        eval_at(s, start + fi);
        a = object_armature(s, &s->objects[object]);
        float* r = rec + (size_t)fi * 10 * (size_t)nk;
        for (int k = 0; k < nk; k++) channels_of_pose(a, order[k], fi ? r - 10 * (size_t)nk + 10 * (size_t)k + 3 : NULL, r + 10 * k);
        if (task) task_set_progress(task, 0.8f * (float)(fi + 1) / (float)frames);
        if (task && task_cancel_requested(task)) {
            ok = false;
            if (err) snprintf(err, (size_t)cap, "%s", TR("Cancelado"));
        }
    }
    a->dyn.show_animated = show;
    sim_set_posing(posing);
    if (!ok) {
        free(keyed), free(order), free(rec);
        eval_at(s, saved);
        return 0;
    }
    static const int CH[10] = { CH_LOC_X, CH_LOC_Y, CH_LOC_Z, CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z, CH_SCALE_X, CH_SCALE_Y, CH_SCALE_Z };
    if (to == BONESIM_BAKE_ACTION) {
        // the active layer's action (an additive one would add the pose on top: the base one then), copied first
        int L = s->layer_active >= 0 && s->layer_active < s->layer_count ? s->layer_active : 0;
        if (L > 0 && s->layers[L].mode == LAYER_ADDITIVE) L = 0;
        int orig = s->objects[object].layer_action[L];
        int backup = scene_action(s, orig) ? scene_copy_action(s, orig) : -1;
        if (backup >= 0) {
            char nm[TL_ACTION_NAME_LEN + 32];
            snprintf(nm, sizeof nm, "%.40s (%s)", s->actions[orig].name, TR("antes do bake"));
            scene_rename_action(s, backup, nm);
        }
        Action* act = anim_object_action(s, object, L, true);
        if (!act) {
            free(keyed), free(order), free(rec);
            if (backup >= 0) scene_remove_action(s, backup);
            if (err) snprintf(err, (size_t)cap, "%s", TR("Memória insuficiente."));
            eval_at(s, saved);
            return 0;
        }
        a = object_armature(s, &s->objects[object]);
        for (int k = 0; k < nk; k++) {
            const Bone* bo = &a->bones[order[k]];
            for (int c = 0; c < 10; c++) {
                FCurve* cu = action_ensure_curve(act, bo->name, CH[c], NULL);
                if (!cu) continue;
                for (int fi = 0; fi < frames; fi++)
                    fcurve_insert(cu, (float)(start + fi), rec[(size_t)fi * 10 * (size_t)nk + 10 * (size_t)k + c]);
            }
        }
        action_touch(act);
        a->dyn.baked_keys = true;
        snprintf(a->dyn.bake_layer, sizeof a->dyn.bake_layer, "=%d|%s", L, backup >= 0 ? s->actions[backup].name : "");
        free(keyed), free(order), free(rec);
        if (task) task_set_progress(task, 1.0f);
        eval_at(s, saved);
        return frames;
    }
    // the layer: an override with quaternion rotations, so the bones show the recorded output exactly
    int active = s->layer_active;
    char name[TL_LAYER_NAME_LEN];
    snprintf(name, sizeof name, "%s: %.40s", TR("Simulação"), s->objects[object].name);
    int layer = anim_layer_add(s, name, LAYER_OVERRIDE);
    if (layer < 0) {
        free(keyed), free(order), free(rec);
        if (err) snprintf(err, (size_t)cap, "%s", TR("Camadas de animação cheias"));
        eval_at(s, saved);
        return 0;
    }
    s->layers[layer].rot_mode = LAYER_ROT_QUATERNION;
    s->layer_active = active;
    a->dyn.baked_keys = true;
    snprintf(a->dyn.bake_layer, sizeof a->dyn.bake_layer, "%s", s->layers[layer].name);
    // straight into the layer's curves (one key per frame and channel; the layer overrides at weight 1, so the value is
    // the pose itself)
    Action* act = anim_object_action(s, object, layer, true);
    if (act) {
        for (int k = 0; k < nk; k++) {
            const Bone* bo = &a->bones[order[k]];
            for (int c = 0; c < 10; c++) {
                FCurve* cu = action_ensure_curve(act, bo->name, CH[c], NULL);
                if (!cu) continue;
                for (int fi = 0; fi < frames; fi++)
                    fcurve_insert(cu, (float)(start + fi), rec[(size_t)fi * 10 * (size_t)nk + 10 * (size_t)k + c]);
            }
        }
        action_touch(act);
    }
    free(keyed), free(order), free(rec);
    if (task) task_set_progress(task, 1.0f);
    eval_at(s, saved);
    return frames;
}

// The channels only the bake's layer l animates (no other layer, or no other enabled one, writes them) at their rest
// values: else they would keep the bake's last evaluated pose.
static void rest_bake_channels(Scene* s, int object, Armature* a, int l, bool enabled_only) {
    const Action* baked = l >= 0 ? scene_action_c(s, s->objects[object].layer_action[l]) : NULL;
    for (int c = 0; baked && c < baked->curve_count; c++) {
        const FCurve* cu = &baked->curves[c];
        int b = cu->bone[0] && cu->channel != CH_PROP ? armature_find_bone(a, cu->bone) : -1;
        if (b < 0) continue;
        bool other = false;
        for (int k = 0; k < s->layer_count && !other; k++) {
            if (k == l || (enabled_only && !anim_layer_enabled(s, k))) continue;
            const Action* act = scene_action_c(s, s->objects[object].layer_action[k]);
            other = act && action_find_curve_c(act, cu->bone, cu->channel, NULL);
        }
        if (other) continue;
        Bone* bo = &a->bones[b];
        float v = anim_channel_default(cu->channel);
        switch (cu->channel) {
        case CH_LOC_X: bo->loc.x = v; break;
        case CH_LOC_Y: bo->loc.y = v; break;
        case CH_LOC_Z: bo->loc.z = v; break;
        case CH_ROT_W: bo->quat[0] = 1.0f; break;
        case CH_ROT_X: bo->quat[1] = 0.0f; break;
        case CH_ROT_Y: bo->quat[2] = 0.0f; break;
        case CH_ROT_Z: bo->quat[3] = 0.0f; break;
        case CH_SCALE_X: bo->scale.x = v; break;
        case CH_SCALE_Y: bo->scale.y = v; break;
        case CH_SCALE_Z: bo->scale.z = v; break;
        default: break;
        }
    }
}

void bonesim_bake_muted_rest(Scene* s) {
    for (int i = 0; i < s->object_count; i++) {
        if (s->objects[i].type != OBJ_ARMATURE) continue;
        Armature* a = object_armature(s, &s->objects[i]);
        if (!a || !a->dyn.baked_keys) continue;
        int l = bonesim_bake_layer(s, i);
        if (l > 0 && !anim_layer_enabled(s, l)) rest_bake_channels(s, i, a, l, true);
    }
}

bool bonesim_unbake_keys(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return false;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || !a->dyn.baked_keys) return false;
    if (a->dyn.bake_layer[0] == '=') { // in the action: the copy from before comes back in its place
        int L = atoi(a->dyn.bake_layer + 1);
        const char* bar = strchr(a->dyn.bake_layer, '|');
        int backup = -1;
        for (int i = 0; bar && bar[1] && i < s->action_cap && backup < 0; i++)
            if (scene_action(s, i) && strcmp(s->actions[i].name, bar + 1) == 0) backup = i;
        Object* o = &s->objects[object];
        if (L < 0 || L >= TL_MAX_ANIM_LAYERS) L = 0;
        int baked = o->layer_action[L];
        if (backup >= 0 && scene_action(s, baked)) {
            char name[TL_ACTION_NAME_LEN];
            snprintf(name, sizeof name, "%s", s->actions[baked].name);
            if (scene_action_users(s, baked) <= 1) scene_remove_action(s, baked);
            o->layer_action[L] = backup;
            scene_rename_action(s, backup, name);
        } else if (!bar || !bar[1]) {
            // there was no action before: the bake's curves go (the bones keyed by it back to rest)
            rest_bake_channels(s, object, a, L, false);
            if (scene_action(s, baked) && scene_action_users(s, baked) <= 1) scene_remove_action(s, baked);
            o->layer_action[L] = -1;
        }
        a = object_armature(s, &s->objects[object]);
        a->dyn.baked_keys = false;
        a->dyn.bake_layer[0] = 0;
        rigphys_reset(s, object);
        anim_evaluate_scene(s, (float)s->frame_current);
        scene_update_world(s);
        return true;
    }
    int l = bonesim_bake_layer(s, object);
    if (l > 0) {
        rest_bake_channels(s, object, a, l, false);
        anim_layer_remove(s, l);
    }
    a->dyn.baked_keys = false;
    a->dyn.bake_layer[0] = 0;
    rigphys_reset(s, object);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return true;
}
