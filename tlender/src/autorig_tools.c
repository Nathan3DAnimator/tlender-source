// The animator's tools on a generated rig (autorig.h): its modules read back from the bone tags, IK/FK snapping both
// ways (and baked over a range), properties that change while a control keeps its visual place (space switch,
// isolate), and selection by module or side.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "autorig.h"
#include "i18n.h"
#include "rig.h"
#include "scene.h"

static int bone_side(const char* name) {
    size_t l = strlen(name);
    if (l < 3 || (name[l - 2] != '.' && name[l - 2] != '_' && name[l - 2] != '-')) return 0;
    char c = (char)(name[l - 1] | 0x20);
    return c == 'l' ? 1 : c == 'r' ? 2 : 0;
}

static void info_init(RigModuleInfo* m, int id) {
    memset(m, 0, sizeof *m);
    m->id = id;
    m->ik_ctrl = m->pole = m->holder = -1;
    for (int k = 0; k < TL_RIG_CHAIN; k++) m->fk[k] = m->ik[k] = m->def[k] = -1;
}

int autorig_modules(const Armature* rig, RigModuleInfo* out, int cap) {
    if (!rig || !rig->autorig_rig) return 0;
    int maxid = -1;
    for (int b = 0; b < rig->bone_count; b++)
        if (rig->bones[b].rig_module > maxid) maxid = rig->bones[b].rig_module;
    if (maxid < 0) return 0;
    // one pass: every module's slots
    RigModuleInfo* all = malloc(sizeof *all * (size_t)(maxid + 1));
    uint8_t* seen = calloc((size_t)maxid + 1, 1);
    int spline0[1024];
    if (!all || !seen || maxid >= 1024) {
        free(all);
        free(seen);
        return 0;
    }
    for (int id = 0; id <= maxid; id++) {
        info_init(&all[id], id);
        spline0[id] = -1;
    }
    for (int b = 0; b < rig->bone_count; b++) {
        const Bone* x = &rig->bones[b];
        int id = x->rig_module;
        if (id < 0) continue;
        RigModuleInfo* m = &all[id];
        if (!seen[id]) {
            seen[id] = 1;
            m->type = x->rig_mtype;
        }
        if (!m->side) m->side = bone_side(x->name);
        int k = x->rig_index < TL_RIG_CHAIN ? x->rig_index : TL_RIG_CHAIN - 1;
        switch (x->rig_kind) {
        case RK_FK:
            m->fk[k] = b;
            if (k + 1 > m->count) m->count = k + 1;
            break;
        case RK_IK: m->ik[k] = b; break;
        case RK_TOE_IK: m->ik[k] = b; break;
        case RK_IK_CTRL: m->ik_ctrl = b; break;
        case RK_POLE: m->pole = b; break;
        case RK_DEF:
            m->def[k] = b;
            if (k + 1 > m->count) m->count = k + 1;
            break;
        case RK_MASTER:
            if (x->rig_index == 0) m->holder = b;
            break;
        case RK_FACE_MASTER:
            if (x->rig_index == 0 && m->holder < 0) m->holder = b;
            break;
        case RK_SPLINE:
            if (x->rig_index == 0 && x->rig_role == RROLE_CTRL) spline0[id] = b;
            break;
        default: break;
        }
        if (x->rig_role == RROLE_CTRL) m->collections |= (int)x->collections;
    }
    int n = 0;
    for (int id = 0; id <= maxid && n < cap; id++) {
        if (!seen[id]) continue;
        RigModuleInfo* m = &all[id];
        switch (m->type) {
        case RMOD_ARM:
        case RMOD_LEG: m->holder = m->ik_ctrl; break;
        case RMOD_NECK: m->holder = m->count > 0 ? m->fk[m->count - 1] : -1; break;
        case RMOD_FINGER: m->holder = m->fk[0]; break;
        case RMOD_CHAIN: m->holder = spline0[id] >= 0 ? spline0[id] : -1; break;
        case RMOD_SPINE: break; // the torso
        case RMOD_LIPS:
        case RMOD_EYELID:
        case RMOD_BROW:
        case RMOD_CHEEK:
        case RMOD_NOSE: break; // the main control (RK_FACE_MASTER 0)
        case RMOD_TONGUE: m->holder = m->fk[0]; break;
        default: m->holder = -1; break;
        }
        if (m->type == RMOD_LIPS || m->type == RMOD_JAW || m->type == RMOD_NOSE || m->type == RMOD_TONGUE) m->side = 0;
        snprintf(m->name, sizeof m->name, "%s%s", TR(rig_module_type_name(m->type)),
                 m->side == 1 ? ".L" : m->side == 2 ? ".R" : "");
        out[n++] = *m;
    }
    free(all);
    free(seen);
    return n;
}

int autorig_bone_module(const Armature* rig, int bone) {
    return rig && bone >= 0 && bone < rig->bone_count ? rig->bones[bone].rig_module : -1;
}

static bool find_module(const Armature* a, int id, RigModuleInfo* out) {
    RigModuleInfo* all = malloc(sizeof *all * 256);
    if (!all) return false;
    int n = autorig_modules(a, all, 256);
    bool found = false;
    for (int i = 0; i < n && !found; i++)
        if (all[i].id == id) {
            *out = all[i];
            found = true;
        }
    free(all);
    return found;
}

static CustomProp* holder_prop(Scene* s, int obj, const Armature* a, int holder, const char* name) {
    if (holder < 0) return NULL;
    int p = rig_prop_find(s, obj, a->bones[holder].name, name);
    return p >= 0 ? &s->rig.props[p] : NULL;
}

static vec3 pose_pos(const Bone* b) { return v3(b->pose.m[12], b->pose.m[13], b->pose.m[14]); }

// The pose matrix with another location (armature space).
static mat4 with_pos(mat4 m, vec3 p) {
    m.m[12] = p.x;
    m.m[13] = p.y;
    m.m[14] = p.z;
    return m;
}

bool autorig_snap(Scene* s, int obj, int module, bool to_fk, bool switch_mode) {
    if (obj < 0 || obj >= s->object_count) return false;
    Armature* a = object_armature(s, &s->objects[obj]);
    RigModuleInfo m;
    if (!a || !find_module(a, module, &m)) return false;
    bool limb = m.type == RMOD_ARM || m.type == RMOD_LEG;
    bool finger_ik = m.type == RMOD_FINGER && m.ik_ctrl >= 0;
    bool spline = m.type == RMOD_SPINE || (m.type == RMOD_CHAIN && m.holder >= 0);
    if (!limb && !finger_ik && !(spline && to_fk)) return false;
    scene_update_world(s);
    if (to_fk) {
        // the FK controls on the chain as it is (the IK chain, or the spline's DEF bones), root first
        for (int k = 0; k < m.count; k++) {
            int src = spline ? m.def[k] : m.ik[k];
            if (src < 0 || m.fk[k] < 0) continue;
            armature_set_pose_matrix(a, m.fk[k], a->bones[src].pose);
            armature_update(a);
        }
    } else if (limb) {
        static const char* const roll[4] = { "Roll", "Heel", "Tip", "Ball" };
        for (int i = 0; i < 4; i++) {
            CustomProp* p = holder_prop(s, obj, a, m.ik_ctrl, roll[i]);
            if (p) p->value = 0.0f;
        }
        scene_update_world(s);
        if (m.ik_ctrl >= 0 && m.fk[2] >= 0) armature_set_pose_matrix(a, m.ik_ctrl, a->bones[m.fk[2]].pose);
        armature_update(a);
        if (m.pole >= 0 && m.fk[0] >= 0 && m.fk[1] >= 0) {
            // the pole in the FK chain's plane, on the joint's side, as far from the joint as it was
            vec3 j0 = pose_pos(&a->bones[m.fk[0]]), j1 = pose_pos(&a->bones[m.fk[1]]), j2 = bone_pose_tail(&a->bones[m.fk[1]]);
            vec3 axis = v3_norm(v3_sub(j2, j0)), u = v3_sub(j1, j0);
            vec3 e = v3_sub(u, v3_scale(axis, v3_dot(u, axis)));
            vec3 pp = pose_pos(&a->bones[m.pole]);
            float dist = v3_len(v3_sub(pp, j1));
            if (dist < 1e-4f) dist = v3_len(u);
            if (v3_len(e) < 1e-6f) { // straight: keep the pole's side
                vec3 w = v3_sub(pp, j0);
                e = v3_sub(w, v3_scale(axis, v3_dot(w, axis)));
            }
            if (v3_len(e) > 1e-9f) {
                vec3 P = v3_add(j1, v3_scale(v3_norm(e), dist));
                armature_set_pose_matrix(a, m.pole, with_pos(a->bones[m.pole].pose, P));
            }
        }
        if (m.ik[3] >= 0 && m.fk[3] >= 0) { // the toe's IK control
            armature_update(a);
            armature_set_pose_matrix(a, m.ik[3], a->bones[m.fk[3]].pose);
        }
    } else { // finger: the tip target at the FK tip
        int last = m.count - 1;
        if (last >= 0 && m.fk[last] >= 0)
            armature_set_pose_matrix(a, m.ik_ctrl, with_pos(a->bones[m.ik_ctrl].pose, bone_pose_tail(&a->bones[m.fk[last]])));
    }
    if (switch_mode) {
        CustomProp* p = holder_prop(s, obj, a, m.holder, "IK_FK");
        if (p) p->value = to_fk ? 1.0f : 0.0f;
    }
    armature_update(a);
    scene_update_world(s);
    return true;
}

// A key of a property, made constant (switches don't blend between keys).
static void key_prop_constant(Scene* s, int obj, const char* bone, const char* prop, float value, float frame, int layer) {
    if (anim_key_prop(s, obj, bone, prop, value, frame, layer) <= 0) return;
    Action* act = anim_object_action(s, obj, layer, false);
    FCurve* c = act ? action_find_curve(act, bone, CH_PROP, prop) : NULL;
    int k = c ? fcurve_find_key(c, frame) : -1;
    if (k >= 0) {
        c->keys[k].interp = INTERP_CONSTANT;
        action_touch(act);
    }
}

int autorig_snap_key(Scene* s, int obj, int module, bool to_fk, int start, int end, int layer) {
    if (obj < 0 || obj >= s->object_count) return 0;
    Armature* a = object_armature(s, &s->objects[obj]);
    RigModuleInfo m;
    if (!a || !find_module(a, module, &m)) return 0;
    if (end < start) {
        int t = start;
        start = end;
        end = t;
    }
    int saved = s->frame_current, frames = 0;
    for (int f = start; f <= end; f++) {
        if (start != end) {
            s->frame_current = f;
            anim_evaluate_scene(s, (float)f);
        }
        if (!autorig_snap(s, obj, module, to_fk, true)) break;
        float fr = (float)f;
        if (to_fk) {
            for (int k = 0; k < m.count; k++)
                if (m.fk[k] >= 0) anim_key_bone(s, obj, m.fk[k], fr, KEY_ALL, layer, 0);
        } else {
            int keyed[3] = { m.ik_ctrl, m.pole, m.ik[3] };
            for (int i = 0; i < 3; i++)
                if (keyed[i] >= 0 && a->bones[keyed[i]].rig_role == RROLE_CTRL)
                    anim_key_bone(s, obj, keyed[i], fr, KEY_ALL, layer, 0);
            static const char* const roll[4] = { "Roll", "Heel", "Tip", "Ball" };
            for (int i = 0; i < 4 && m.ik_ctrl >= 0; i++) {
                CustomProp* p = holder_prop(s, obj, a, m.ik_ctrl, roll[i]);
                if (p) anim_key_prop(s, obj, a->bones[m.ik_ctrl].name, roll[i], p->value, fr, layer);
            }
        }
        if (m.holder >= 0 && holder_prop(s, obj, a, m.holder, "IK_FK"))
            key_prop_constant(s, obj, a->bones[m.holder].name, "IK_FK", to_fk ? 1.0f : 0.0f, fr, layer);
        frames++;
    }
    if (start != end) {
        s->frame_current = saved;
        anim_evaluate_scene(s, (float)saved);
    }
    scene_update_world(s);
    return frames;
}

// Keys a bone's channels at frame with the values its animation has there (not the current ones).
static void key_bone_as_animated(Scene* s, int obj, Armature* a, int b, float frame, int layer) {
    Bone* x = &a->bones[b];
    vec3 loc = x->loc, scale = x->scale;
    float q[4];
    memcpy(q, x->quat, sizeof q);
    float v[10];
    anim_target_values(s, obj, b, frame, v);
    x->loc = v3(v[0], v[1], v[2]);
    x->quat[0] = v[9];
    x->quat[1] = v[3];
    x->quat[2] = v[4];
    x->quat[3] = v[5];
    x->scale = v3(v[6], v[7], v[8]);
    anim_key_bone(s, obj, b, frame, KEY_ALL, layer, 0);
    x->loc = loc;
    memcpy(x->quat, q, sizeof q);
    x->scale = scale;
}

bool autorig_prop_set_keep(Scene* s, int obj, const char* bone, const char* prop, float value, bool key, float frame,
                           int layer) {
    if (obj < 0 || obj >= s->object_count) return false;
    Armature* a = object_armature(s, &s->objects[obj]);
    int b = a ? armature_find_bone(a, bone) : -1;
    int p = rig_prop_find(s, obj, bone, prop);
    if (b < 0 || p < 0) return false;
    scene_update_world(s);
    mat4 before = a->bones[b].pose;
    float old = s->rig.props[p].value;
    if (key) { // the frame before holds the old space and the place the animation has there
        key_prop_constant(s, obj, bone, prop, old, frame - 1.0f, layer);
        key_bone_as_animated(s, obj, a, b, frame - 1.0f, layer);
    }
    p = rig_prop_find(s, obj, bone, prop); // keys may not move the property, but stay safe
    s->rig.props[p].value = rig_prop_clamp(&s->rig.props[p], value);
    scene_update_world(s);
    armature_set_pose_matrix(a, b, before);
    armature_update(a);
    scene_update_world(s);
    if (key) {
        key_prop_constant(s, obj, bone, prop, s->rig.props[p].value, frame, layer);
        anim_key_bone(s, obj, b, frame, KEY_ALL, layer, 0);
    }
    return true;
}

int autorig_space_names(const Scene* s, int obj, const char* bone, const char* prop, char names[][32], int cap) {
    int p = rig_prop_find(s, obj, bone, prop);
    if (p < 0) return 0;
    const char* d = s->rig.props[p].desc;
    int n = 0;
    while (*d && n < cap) {
        const char* e = strchr(d, '|');
        size_t l = e ? (size_t)(e - d) : strlen(d);
        snprintf(names[n++], 32, "%.*s", (int)(l < 31 ? l : 31), d);
        if (!e) break;
        d = e + 1;
    }
    return n;
}

int autorig_select_module(Armature* rig, int module, bool extend) {
    if (!rig) return 0;
    if (!extend) armature_select_all(rig, 1, false);
    int n = 0, first = -1;
    for (int b = 0; b < rig->bone_count; b++) {
        Bone* x = &rig->bones[b];
        if (x->rig_module != module || x->rig_role != RROLE_CTRL || !armature_bone_visible(rig, b)) continue;
        x->select = true;
        if (first < 0) first = b;
        n++;
    }
    if (first >= 0 && (rig->active < 0 || rig->bones[rig->active].rig_module != module)) rig->active = first;
    return n;
}

int autorig_select_side(Armature* rig, int side, bool extend) {
    if (!rig) return 0;
    if (!extend) armature_select_all(rig, 1, false);
    int n = 0;
    for (int b = 0; b < rig->bone_count; b++) {
        Bone* x = &rig->bones[b];
        if (x->rig_role != RROLE_CTRL || bone_side(x->name) != side || !armature_bone_visible(rig, b)) continue;
        x->select = true;
        n++;
    }
    return n;
}
