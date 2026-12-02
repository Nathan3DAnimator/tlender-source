// Locks in time and Reach (pose_lock.h, plan items AM29 and AM8).
#include "pose_lock.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "fbik_char.h"
#include "platform.h"
#include "pose_drag.h"
#include "pose_ref.h"
#include "pose_rigout.h"

float poselock_weight(const PoseLockSpec* k, int frame) {
    float w;
    if (frame >= k->frame_start && frame <= k->frame_end) return 1.0f;
    if (frame < k->frame_start) {
        if (k->ease_in <= 0 || frame <= k->frame_start - k->ease_in - 1) return 0.0f;
        w = 1.0f - (float)(k->frame_start - frame) / (float)(k->ease_in + 1);
    } else {
        if (k->ease_out <= 0 || frame >= k->frame_end + k->ease_out + 1) return 0.0f;
        w = 1.0f - (float)(frame - k->frame_end) / (float)(k->ease_out + 1);
    }
    return w * w * (3.0f - 2.0f * w);
}

static void channels_get(const Bone* b, float* v) {
    v[0] = b->loc.x, v[1] = b->loc.y, v[2] = b->loc.z;
    memcpy(&v[3], b->quat, 4 * sizeof(float));
    v[7] = b->scale.x, v[8] = b->scale.y, v[9] = b->scale.z;
}

static void channels_set(Bone* b, const float* v) {
    b->loc = v3(v[0], v[1], v[2]);
    memcpy(b->quat, &v[3], 4 * sizeof(float));
    b->scale = v3(v[7], v[8], v[9]);
}

bool poselock_bounds_record(Scene* s, int object, const int* bones, int n, int first, int last, PoseLockBounds* out) {
    memset(out, 0, sizeof *out);
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || n <= 0) return n == 0;
    out->values = malloc(sizeof(float) * 10 * 2 * (size_t)n);
    if (!out->values) return false;
    out->n = n;
    out->frame[0] = first - 1, out->frame[1] = last + 1;
    for (int k = 0; k < 2; k++) {
        anim_evaluate_scene(s, (float)out->frame[k]);
        for (int i = 0; i < n; i++) channels_get(&a->bones[bones[i]], &out->values[((size_t)k * (size_t)n + (size_t)i) * 10]);
    }
    return true;
}

int poselock_bounds_key(Scene* s, int object, const int* bones, const PoseLockBounds* b, int layer) {
    Armature* a = object_armature(s, &s->objects[object]);
    int keys = 0;
    for (int k = 0; a && b->values && k < 2; k++) {
        anim_evaluate_scene(s, (float)b->frame[k]);
        for (int i = 0; i < b->n; i++) {
            channels_set(&a->bones[bones[i]], &b->values[((size_t)k * (size_t)b->n + (size_t)i) * 10]);
            int r = anim_key_bone(s, object, bones[i], (float)b->frame[k], KEY_ROT | KEY_LOC, layer, KEYF_AVAILABLE);
            if (r > 0) keys += r;
        }
    }
    free(b->values);
    return keys;
}

static vec3 d3(const double p[3]) { return v3((float)p[0], (float)p[1], (float)p[2]); }

int poselock_bake(Scene* s, int object, const PoseLockSpec* specs, int count, int layer, PoseLockReport* rep) {
    PoseLockReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    if (!s || !specs || count <= 0 || count > 8 || object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count || s->layers[layer].lock) return 0;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || !a->charmap || charmap_bone(a, a->charmap, CR_HIPS) < 0) return 0;
    const CharMap* m = a->charmap;
    int f0 = 1 << 30, f1 = -(1 << 30);
    for (int k = 0; k < count; k++) {
        if (charmap_bone(a, m, specs[k].role) < 0 || specs[k].frame_end < specs[k].frame_start) return 0;
        int lo = specs[k].frame_start - (specs[k].ease_in > 0 ? specs[k].ease_in : 0), hi = specs[k].frame_end + (specs[k].ease_out > 0 ? specs[k].ease_out : 0);
        if (lo < f0) f0 = lo;
        if (hi > f1) f1 = hi;
    }
    int frames = f1 - f0 + 1, nb = a->bone_count;
    PoseRig rig;
    bool control = poserig_is_control_rig(a, m);
    PoseDragHooks hooks;
    memset(&hooks, 0, sizeof hooks);
    if (control) {
        poserig_init(&rig, s, object);
        hooks = poserig_hooks(&rig);
        poserig_begin(&rig);
    }
    float* rec = malloc(sizeof *rec * 10 * (size_t)nb * (size_t)frames);
    unsigned char* touched = calloc((size_t)nb + 1, 1);
    unsigned char* moved = calloc((size_t)nb + 1, 1);
    int* list = malloc(sizeof *list * ((size_t)nb + 1));
    bool* mv = malloc(sizeof *mv * ((size_t)nb + 1));
    CharIk* ik = malloc(sizeof *ik);
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!rec || !touched || !moved || !list || !mv || !ik || !anim_state_save(s, &st)) {
        free(rec), free(touched), free(moved), free(list), free(mv), free(ik);
        return 0;
    }
    float dt = s->fps > 1e-6f ? 1.0f / s->fps : 0.0f;
    // where each lock holds: the joint's place and orientation at its first frame, in the animation as it is
    vec3 place[8];
    float hold_rot[8][4];
    for (int k = 0; k < count; k++) {
        anim_evaluate_scene(s, (float)specs[k].frame_start);
        scene_update_world(s);
        int b = charmap_bone(a, m, specs[k].role);
        place[k] = specs[k].has_place ? specs[k].place : bone_pose_head(&a->bones[b]);
        charpose_bone_rotation(&a->bones[b], false, hold_rot[k]);
    }
    float floor_rest = posedrag_rest_floor(a, m);
    PoseSnap snap;
    memset(&snap, 0, sizeof snap);
    vec3 prev_before[8], prev_after[8];
    memset(prev_before, 0, sizeof prev_before);
    memset(prev_after, 0, sizeof prev_after);
    double spent = 0.0;
    for (int fi = 0; fi < frames; fi++) {
        int frame = f0 + fi;
        anim_evaluate_scene(s, (float)frame);
        scene_update_world(s);
        posesnap_take(&snap, a);
        double t0 = tl_time_seconds();
        // the map's joint limits hold (a fix does not bend a knee the wrong way)
        bool limits = false;
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) limits = limits || m->roles[r].has_limit;
        bool move_hips = false;
        for (int k = 0; k < count; k++) move_hips = move_hips || specs[k].move_hips;
        unsigned flags = limits ? 0u : CHARIK_NO_LIMITS;
        bool built = charik_build(a, m, flags, ik);
        if (built && hooks.tree) hooks.tree(hooks.user, a, m, ik);
        FbikEffector eff[12];
        int ne = 0, eff_of[8];
        vec3 before[8];
        for (int k = 0; built && k < count; k++) {
            const PoseLockSpec* sp = &specs[k];
            eff_of[k] = -1;
            int j = ik->joint_of_role[sp->role];
            if (j < 0) continue;
            vec3 now = d3(ik->joints[j].pos), tgt = now;
            before[k] = now;
            float w = poselock_weight(sp, frame);
            bool act = false;
            if (sp->reach) {
                if (w > 0.0f) tgt = v3_add(now, v3_scale(sp->offset, w)), act = true;
            } else if (w > 0.0f) {
                vec3 held = place[k];
                if (sp->only_xy) held.z = now.z;
                tgt = v3_add(now, v3_scale(v3_sub(held, now), w));
                act = true;
            }
            if (sp->floor) {
                int side = charrole_side(sp->role) == 2 ? 1 : 0;
                bool foot = sp->role == CR_FOOT_L || sp->role == CR_FOOT_R;
                float min_z = sp->floor_z + (foot ? posedrag_ankle_height(a, m, side) : 0.0f);
                (void)floor_rest;
                if (tgt.z < min_z) tgt.z = min_z, act = true;
            }
            if (!act) continue;
            FbikEffector* e = &eff[ne];
            memset(e, 0, sizeof *e);
            e->joint = j;
            e->use_pos = true;
            e->pin = true;
            e->weight = 1.0;
            e->pos[0] = tgt.x, e->pos[1] = tgt.y, e->pos[2] = tgt.z;
            // the orientation: the one held (blended in), else the one the animation has: the foot does not roll with the fix
            float q[4];
            for (int c = 0; c < 4; c++) q[c] = (float)ik->joints[j].rot[c];
            if (sp->rotation && !sp->reach) {
                float out[4];
                quat_slerp(q, hold_rot[k], w, out);
                memcpy(q, out, sizeof q);
            }
            e->use_rot = true;
            for (int c = 0; c < 4; c++) e->rot[c] = q[c];
            eff_of[k] = ne++;
        }
        if (built && ne > 0) {
            int pins = ne;
            // what is not being corrected stays: the other hands and feet where they are, the hips and the head too
            static const int keep[6] = { CR_FOOT_L, CR_FOOT_R, CR_HAND_L, CR_HAND_R, CR_HIPS, CR_HEAD };
            for (int q = 0; q < 6 && ne < 12; q++) {
                if (move_hips && keep[q] == CR_HIPS) continue;
                int j = ik->joint_of_role[keep[q]];
                bool taken = false;
                for (int e2 = 0; e2 < pins; e2++) taken = taken || eff[e2].joint == j;
                if (j < 0 || taken) continue;
                FbikEffector* e = &eff[ne++];
                memset(e, 0, sizeof *e);
                e->joint = j;
                e->use_pos = keep[q] != CR_HEAD;
                e->use_rot = true;
                e->pin = keep[q] == CR_FOOT_L || keep[q] == CR_FOOT_R; // a foot that stands goes on standing
                e->weight = keep[q] == CR_HIPS ? 4.0 : 1.0;
                memcpy(e->pos, ik->joints[j].pos, sizeof e->pos);
                memcpy(e->rot, ik->joints[j].rot, sizeof e->rot);
            }
            FbikParams fp;
            charik_params(ik, &fp);
            fp.use_limits = limits;
            fp.root_stiffness = move_hips ? 0.2 : 8.0;
            FbikResult fr;
            memset(&fr, 0, sizeof fr);
            if (charik_solve(ik, eff, ne, &fp, &fr)) {
                if (hooks.write) {
                    hooks.write(hooks.user, a, m, ik);
                    hooks.write(hooks.user, a, m, ik); // a control written before the one it follows
                } else charik_write_pose(a, m, ik);
            }
        }
        spent += tl_time_seconds() - t0;
        if (control) scene_update_world(s);
        int changed = posesnap_changed(&snap, a, list, mv, nb);
        for (int c = 0; c < changed && c < nb; c++) {
            if (control && !poserig_keyable(a, list[c], false)) continue;
            touched[list[c]] = 1;
            if (mv[c]) moved[list[c]] = 1;
        }
        for (int b = 0; b < nb; b++) channels_get(&a->bones[b], &rec[((size_t)fi * (size_t)nb + (size_t)b) * 10]);
        // the measures: how far each held joint is from its place, how fast it moved along the floor before and after
        for (int k = 0; k < count; k++) {
            const PoseLockSpec* sp = &specs[k];
            int b = charmap_bone(a, m, sp->role);
            vec3 after = bone_pose_head(&a->bones[b]);
            bool inside = frame >= sp->frame_start && frame <= sp->frame_end;
            if (inside && eff_of[k] >= 0) {
                vec3 want = v3((float)eff[eff_of[k]].pos[0], (float)eff[eff_of[k]].pos[1], (float)eff[eff_of[k]].pos[2]);
                rep->worst_error = fmaxf(rep->worst_error, v3_len(v3_sub(after, want)));
            }
            if (inside && frame > sp->frame_start && dt > 0.0f && built) {
                float db = sqrtf((before[k].x - prev_before[k].x) * (before[k].x - prev_before[k].x) + (before[k].y - prev_before[k].y) * (before[k].y - prev_before[k].y));
                float da = sqrtf((after.x - prev_after[k].x) * (after.x - prev_after[k].x) + (after.y - prev_after[k].y) * (after.y - prev_after[k].y));
                rep->slide_before = fmaxf(rep->slide_before, db / dt);
                rep->slide_after = fmaxf(rep->slide_after, da / dt);
            }
            prev_before[k] = built ? before[k] : after;
            prev_after[k] = after;
        }
    }
    posesnap_free(&snap);
    int* tl = malloc(sizeof *tl * ((size_t)nb + 1));
    int tn = 0;
    for (int b = 0; b < nb; b++)
        if (touched[b]) {
            rep->bones_keyed++;
            if (tl) tl[tn++] = b;
        }
    PoseLockBounds bounds;
    bool have_bounds = tl && rep->bones_keyed && poselock_bounds_record(s, object, tl, tn, f0, f1, &bounds);
    for (int fi = 0; fi < frames && rep->bones_keyed; fi++) {
        int frame = f0 + fi;
        anim_evaluate_scene(s, (float)frame);
        for (int b = 0; b < nb; b++) {
            if (!touched[b]) continue;
            channels_set(&a->bones[b], &rec[((size_t)fi * (size_t)nb + (size_t)b) * 10]);
            int keyed = anim_key_bone(s, object, b, (float)frame, KEY_ROT | (moved[b] ? KEY_LOC : 0), layer, 0);
            if (keyed > 0) rep->keys += keyed;
        }
    }
    if (have_bounds) rep->keys += poselock_bounds_key(s, object, tl, &bounds, layer);
    free(tl);
    rep->frames = rep->bones_keyed ? frames : 0;
    rep->ms_per_frame = frames ? spent * 1000.0 / (double)frames : 0.0;
    free(rec), free(touched), free(moved), free(list), free(mv), free(ik);
    anim_state_restore(s, &st);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return rep->frames;
}
