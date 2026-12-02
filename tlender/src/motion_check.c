// Motion Check (motion_check.h, plan item AM8).
#include "motion_check.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "i18n.h"
#include "joint_limits.h"
#include "pose_drag.h"
#include "pose_lock.h"

static const char* const KIND_NAME[MCK_COUNT] = { N_("Pé deslizando"), N_("Junta estourando"), N_("Pé atravessando o chão"), N_("Limite da junta violado") };
const char* motioncheck_kind_name(int kind) { return kind >= 0 && kind < MCK_COUNT ? KIND_NAME[kind] : ""; }

static void params_fill(const MotionCheckParams* in, MotionCheckParams* p) {
    if (in) *p = *in;
    else memset(p, 0, sizeof *p);
    if (p->contact_height <= 0.0f) p->contact_height = 0.04f;
    if (p->slide_speed <= 0.0f) p->slide_speed = 0.03f;
    if (p->step_speed <= 0.0f) p->step_speed = 1.5f;
    if (p->pop_degrees <= 0.0f) p->pop_degrees = 25.0f;
    if (p->floor_depth <= 0.0f) p->floor_depth = 0.01f;
    if (p->limit_degrees <= 0.0f) p->limit_degrees = 2.0f;
}

// An issue of a kind and a role that goes on from the frame before: its range grows; else a new one.
static void add_issue(MotionIssue* out, int cap, int* n, int kind, int role, int frame_from, int frame, float value, bool flip) {
    for (int i = *n - 1; i >= 0 && i < cap; i--) {
        MotionIssue* is = &out[i];
        if (is->kind != kind || is->role != role || is->flip != flip) continue;
        if (is->frame_end >= frame_from - 1) {
            if (frame > is->frame_end) is->frame_end = frame;
            if (value > is->value) is->value = value, is->worst_frame = frame;
            return;
        }
        break;
    }
    if (*n < cap) {
        MotionIssue* is = &out[*n];
        is->kind = kind, is->role = role, is->frame_start = frame_from, is->frame_end = frame, is->worst_frame = frame, is->value = value, is->flip = flip;
    }
    (*n)++;
}

static float quat_angle_deg(const float a[4], const float b[4]) {
    float inv[4], d[4];
    quat_conjugate(b, inv);
    quat_mul(a, inv, d);
    return 2.0f * atan2f(sqrtf(d[1] * d[1] + d[2] * d[2] + d[3] * d[3]), fabsf(d[0])) * 180.0f / TL_PI;
}

int motion_check(Scene* s, int object, int frame_start, int frame_end, const MotionCheckParams* pin, MotionIssue* out, int cap) {
    if (!s || object < 0 || object >= s->object_count || frame_end < frame_start) return 0;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || !a->charmap || charmap_bone(a, a->charmap, CR_HIPS) < 0) return 0;
    const CharMap* m = a->charmap;
    MotionCheckParams p;
    params_fill(pin, &p);
    int frames = frame_end - frame_start + 1;
    float floor = p.has_floor ? p.floor_z : posedrag_rest_floor(a, m);
    float hip = a->bones[charmap_bone(a, m, CR_HIPS)].head.z - posedrag_rest_floor(a, m);
    if (!(hip > 1e-5f)) hip = 1.0f;
    float dt = s->fps > 1e-6f ? 1.0f / s->fps : 1.0f / 24.0f;
    // what is looked at, sampled at every frame: the ankles, the channel of every bone posed for a role, the limits
    int roles[CR_COUNT], nr = 0;
    for (int r = CR_HIPS; r < CR_COUNT; r++)
        if (charmap_control(a, m, r) >= 0 && !charrole_is_twist(r)) roles[nr++] = r;
    vec3* foot = malloc(sizeof *foot * 2 * (size_t)frames);
    float (*quat)[4] = malloc(sizeof *quat * (size_t)frames * (size_t)(nr > 0 ? nr : 1));
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!foot || !quat || !anim_state_save(s, &st)) {
        free(foot), free(quat);
        return 0;
    }
    int n = 0;
    static const int foot_role[2] = { CR_FOOT_L, CR_FOOT_R };
    float ankle[2];
    for (int side = 0; side < 2; side++) ankle[side] = posedrag_ankle_height(a, m, side);
    for (int fi = 0; fi < frames; fi++) {
        int frame = frame_start + fi;
        anim_evaluate_scene(s, (float)frame);
        scene_update_world(s);
        for (int side = 0; side < 2; side++) {
            int b = charmap_bone(a, m, foot_role[side]);
            foot[2 * fi + side] = b >= 0 ? bone_pose_head(&a->bones[b]) : v3(0, 0, 1e9f);
        }
        for (int k = 0; k < nr; k++) memcpy(quat[(size_t)fi * (size_t)nr + (size_t)k], a->bones[charmap_control(a, m, roles[k])].quat, 4 * sizeof(float));
        // through the floor, and beyond a limit: seen at the frame itself
        for (int side = 0; side < 2; side++) {
            if (charmap_bone(a, m, foot_role[side]) < 0) continue;
            float below = floor + ankle[side] - foot[2 * fi + side].z;
            if (below > p.floor_depth * hip) add_issue(out, cap, &n, MCK_FOOT_FLOOR, foot_role[side], frame, frame, below, false);
        }
        int over_roles[CR_COUNT];
        float excess[CR_COUNT][3];
        int over = charlimit_check(a, m, over_roles, excess, CR_COUNT);
        for (int k = 0; k < over && k < CR_COUNT; k++) {
            float worst = fmaxf(fabsf(excess[k][0]), fmaxf(fabsf(excess[k][1]), fabsf(excess[k][2]))) * 180.0f / TL_PI;
            if (worst > p.limit_degrees) add_issue(out, cap, &n, MCK_LIMIT, over_roles[k], frame, frame, worst, false);
        }
    }
    // sliding: on the floor at this frame and the one before, and moving along it
    for (int fi = 1; fi < frames; fi++)
        for (int side = 0; side < 2; side++) {
            vec3 p0 = foot[2 * (fi - 1) + side], p1 = foot[2 * fi + side];
            if (p0.z > 1e8f) continue;
            float lim = floor + ankle[side] + p.contact_height * hip;
            if (p0.z > lim || p1.z > lim) continue;
            float speed = sqrtf((p1.x - p0.x) * (p1.x - p0.x) + (p1.y - p0.y) * (p1.y - p0.y)) / dt;
            if (speed > p.slide_speed * hip && speed < p.step_speed * hip)
                add_issue(out, cap, &n, MCK_FOOT_SLIDE, foot_role[side], frame_start + fi - 1, frame_start + fi, speed, false);
        }
    // popping: a turn in one frame much larger than in the frames beside it; or the quaternion changes sign
    for (int k = 0; k < nr; k++)
        for (int fi = 1; fi < frames; fi++) {
            const float* q0 = quat[(size_t)(fi - 1) * (size_t)nr + (size_t)k];
            const float* q1 = quat[(size_t)fi * (size_t)nr + (size_t)k];
            float dot = q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3];
            if (dot < -0.5f) { // nearly the opposite quaternion: the same orientation written with the other sign
                add_issue(out, cap, &n, MCK_JOINT_POP, roles[k], frame_start + fi, frame_start + fi, quat_angle_deg(q1, q0), true);
                continue;
            }
            float turn = quat_angle_deg(q1, q0);
            if (turn < p.pop_degrees) continue;
            float before = fi >= 2 ? quat_angle_deg(q0, quat[(size_t)(fi - 2) * (size_t)nr + (size_t)k]) : 0.0f;
            float back = fi + 1 < frames ? quat_angle_deg(quat[(size_t)(fi + 1) * (size_t)nr + (size_t)k], q1) : 0.0f;
            // the jump out (calm before) or the jump back (calm after): both belong to the same pop
            if (turn > 3.0f * before || turn > 3.0f * back) add_issue(out, cap, &n, MCK_JOINT_POP, roles[k], frame_start + fi, frame_start + fi, turn, false);
        }
    free(foot), free(quat);
    anim_state_restore(s, &st);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    // in the order of the frames
    int m2 = n < cap ? n : cap;
    for (int i = 1; i < m2; i++) {
        MotionIssue t = out[i];
        int j = i;
        for (; j > 0 && out[j - 1].frame_start > t.frame_start; j--) out[j] = out[j - 1];
        out[j] = t;
    }
    return n;
}

void motion_check_text(const MotionIssue* is, char* out, size_t cap) {
    char label[80];
    charrole_label(is->role, label, sizeof label);
    char range[48];
    if (is->frame_start == is->frame_end) snprintf(range, sizeof range, tr("quadro %d"), is->frame_start);
    else snprintf(range, sizeof range, tr("quadros %d a %d"), is->frame_start, is->frame_end);
    const char* kind = tr(motioncheck_kind_name(is->kind));
    switch (is->kind) {
    case MCK_FOOT_SLIDE: snprintf(out, cap, "%s: %s, %s, %.1f cm/s", kind, label, range, (double)(is->value * 100.0f)); break;
    case MCK_FOOT_FLOOR: snprintf(out, cap, "%s: %s, %s, %.1f cm", kind, label, range, (double)(is->value * 100.0f)); break;
    case MCK_JOINT_POP:
        if (is->flip) snprintf(out, cap, "%s: %s, %s (%s)", kind, label, range, tr("o quaternion troca de sinal"));
        else snprintf(out, cap, "%s: %s, %s, %.0f°", kind, label, range, (double)is->value);
        break;
    default: snprintf(out, cap, "%s: %s, %s, %.0f°", kind, label, range, (double)is->value); break;
    }
}

// Keys the rotation of the bone posed for a role at a frame from the channels it has now.
static int key_role(Scene* s, int object, const Armature* a, const CharMap* m, int role, int frame, int layer) {
    int b = charmap_control(a, m, role);
    return b >= 0 ? anim_key_bone(s, object, b, (float)frame, KEY_ROT, layer, 0) : 0;
}

int motion_check_fix(Scene* s, int object, const MotionIssue* is, const MotionCheckParams* pin, int layer) {
    if (!s || !is || object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count || s->layers[layer].lock) return 0;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || !a->charmap) return 0;
    const CharMap* m = a->charmap;
    MotionCheckParams p;
    params_fill(pin, &p);
    float floor = p.has_floor ? p.floor_z : posedrag_rest_floor(a, m);
    if (is->kind == MCK_FOOT_SLIDE || is->kind == MCK_FOOT_FLOOR) {
        PoseLockSpec k;
        memset(&k, 0, sizeof k);
        k.role = is->role;
        k.frame_start = is->frame_start, k.frame_end = is->frame_end;
        k.floor = true, k.floor_z = floor;
        if (is->kind == MCK_FOOT_SLIDE) {
            // held where it stood for as long as it stays on the floor (letting go of a foot that still stands would
            // be a slide of its own); let go over a few frames when it lifts
            k.only_xy = true;
            int b = charmap_bone(a, m, is->role), side = is->role == CR_FOOT_R ? 1 : 0;
            float hip = a->bones[charmap_bone(a, m, CR_HIPS)].head.z - posedrag_rest_floor(a, m);
            if (!(hip > 1e-5f)) hip = 1.0f;
            float on = floor + posedrag_ankle_height(a, m, side) + p.contact_height * hip;
            AnimStateSave st;
            memset(&st, 0, sizeof st);
            if (b >= 0 && anim_state_save(s, &st)) {
                int f = is->frame_end + 1;
                for (; f <= s->frame_end; f++) {
                    anim_evaluate_scene(s, (float)f);
                    scene_update_world(s);
                    if (bone_pose_head(&a->bones[b]).z > on) break;
                }
                k.frame_end = f - 1;
                anim_state_restore(s, &st);
            }
            k.ease_out = k.frame_end < s->frame_end ? 3 : 0;
        }
        else k.reach = true, k.move_hips = true;                       // only lifted: the body comes up with the feet
        PoseLockReport rep;
        return poselock_bake(s, object, &k, 1, layer, &rep);
    }
    int bone = charmap_control(a, m, is->role);
    if (bone < 0) return 0;
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!anim_state_save(s, &st)) return 0;
    int keyed = 0;
    if (is->kind == MCK_LIMIT) {
        // record first, then key: keying a frame changes what the frames after it evaluate to
        int frames = is->frame_end - is->frame_start + 1, nb = a->bone_count;
        float (*q)[4] = malloc(sizeof *q * (size_t)frames * (size_t)nb);
        unsigned char* touched = calloc((size_t)nb + 1, 1);
        if (q && touched) {
            for (int fi = 0; fi < frames; fi++) {
                anim_evaluate_scene(s, (float)(is->frame_start + fi));
                scene_update_world(s);
                PoseSnap snap;
                memset(&snap, 0, sizeof snap);
                posesnap_take(&snap, a);
                charlimit_clamp(a, m);
                for (int b = 0; b < nb; b++) {
                    memcpy(q[(size_t)fi * (size_t)nb + (size_t)b], a->bones[b].quat, 4 * sizeof(float));
                    if (memcmp(snap.quat[b], a->bones[b].quat, 4 * sizeof(float)) != 0) touched[b] = 1;
                }
                posesnap_free(&snap);
            }
            int tl[1024], tn = 0;
            for (int b = 0; b < nb && tn < 1024; b++)
                if (touched[b]) tl[tn++] = b;
            PoseLockBounds bounds;
            bool have = poselock_bounds_record(s, object, tl, tn, is->frame_start, is->frame_end, &bounds);
            for (int fi = 0; fi < frames; fi++) {
                anim_evaluate_scene(s, (float)(is->frame_start + fi));
                bool any = false;
                for (int b = 0; b < nb; b++) {
                    if (!touched[b]) continue;
                    memcpy(a->bones[b].quat, q[(size_t)fi * (size_t)nb + (size_t)b], 4 * sizeof(float));
                    any = anim_key_bone(s, object, b, (float)(is->frame_start + fi), KEY_ROT, layer, 0) > 0 || any;
                }
                keyed += any;
            }
            if (have) poselock_bounds_key(s, object, tl, &bounds, layer);
        }
        free(q), free(touched);
    } else if (is->kind == MCK_JOINT_POP && is->flip) {
        // from the flip on, every frame that has the other sign is keyed with the sign of the frame before the flip
        anim_evaluate_scene(s, (float)(is->frame_start - 1));
        float ref[4];
        memcpy(ref, a->bones[bone].quat, sizeof ref);
        int last = s->frame_end > is->frame_end ? s->frame_end : is->frame_end;
        for (int f = is->frame_start; f <= last; f++) {
            anim_evaluate_scene(s, (float)f);
            float* q = a->bones[bone].quat;
            float dot = q[0] * ref[0] + q[1] * ref[1] + q[2] * ref[2] + q[3] * ref[3];
            if (dot < 0.0f) {
                for (int c = 0; c < 4; c++) q[c] = -q[c];
                keyed += key_role(s, object, a, m, is->role, f, layer) > 0;
            }
            memcpy(ref, q, sizeof ref);
        }
    } else if (is->kind == MCK_JOINT_POP) {
        // the frames of the pop take the turn between the calm frame before and the calm frame after
        float q0[4], q1[4];
        anim_evaluate_scene(s, (float)(is->frame_start - 1));
        memcpy(q0, a->bones[bone].quat, sizeof q0);
        // the pop ends where the joint is back near where it was: the first frame after the range within a few degrees
        // of the frame before, else the frame after the range
        int back = is->frame_end + 1;
        anim_evaluate_scene(s, (float)back);
        memcpy(q1, a->bones[bone].quat, sizeof q1);
        int span = back - (is->frame_start - 1);
        PoseLockBounds bounds;
        bool have = poselock_bounds_record(s, object, &bone, 1, is->frame_start, back - 1, &bounds);
        for (int f = is->frame_start; f < back; f++) {
            anim_evaluate_scene(s, (float)f);
            float t = (float)(f - (is->frame_start - 1)) / (float)span, q[4];
            quat_slerp(q0, q1, t, q);
            memcpy(a->bones[bone].quat, q, sizeof q);
            keyed += key_role(s, object, a, m, is->role, f, layer) > 0;
        }
        if (have) poselock_bounds_key(s, object, &bone, &bounds, layer);
    }
    anim_state_restore(s, &st);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return keyed;
}
