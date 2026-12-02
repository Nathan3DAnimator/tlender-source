// Tools on the editable motion path (trail_tools.h, plan item AM9).
#include "trail_tools.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"

static const char* target_bone(const Scene* s, int object, int bone) {
    if (bone < 0) return "";
    const Armature* a = object_armature_c(s, &s->objects[object]);
    return a && bone < a->bone_count ? a->bones[bone].name : NULL;
}

// The curves of the target's transform on the layer (not its properties).
static bool is_target_curve(const FCurve* c, const char* bone) { return strcmp(c->bone, bone) == 0 && !c->prop[0]; }

int trail_keyed_frames(const Scene* s, int object, int bone, int layer, int* out, int cap) {
    if (!s || object < 0 || object >= s->object_count) return 0;
    const char* name = target_bone(s, object, bone);
    const Action* act = name ? anim_object_action((Scene*)s, object, layer, false) : NULL;
    int n = 0;
    for (int c = 0; act && c < act->curve_count; c++) {
        const FCurve* fc = &act->curves[c];
        if (!is_target_curve(fc, name)) continue;
        for (int k = 0; k < fc->count; k++) {
            int f = (int)lroundf(fc->keys[k].frame);
            bool have = false;
            for (int i = 0; i < n && !have; i++) have = out[i] == f;
            if (have) continue;
            if (n < cap) {
                int at = n++;
                for (; at > 0 && out[at - 1] > f; at--) out[at] = out[at - 1];
                out[at] = f;
            }
        }
    }
    return n;
}

static vec3 point_at(Scene* s, int object, int bone, int frame) {
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    return motion_trail_point(s, object, bone);
}

int trail_smooth(Scene* s, int object, int bone, const int* frames, int n, float strength, int layer) {
    if (!s || !frames || n <= 0 || layer < 0 || layer >= s->layer_count || s->layers[layer].lock) return 0;
    int keys[512];
    int nk = trail_keyed_frames(s, object, bone, layer, keys, 512);
    if (nk < 3) return 0;
    if (strength < 0.0f) strength = 0.0f;
    if (strength > 1.0f) strength = 1.0f;
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!anim_state_save(s, &st)) return 0;
    vec3* pts = malloc(sizeof *pts * (size_t)nk);
    int* which = malloc(sizeof *which * (size_t)nk);
    vec3* target = malloc(sizeof *target * (size_t)nk);
    int moved = 0;
    if (pts && which && target) {
        for (int i = 0; i < nk; i++) pts[i] = point_at(s, object, bone, keys[i]);
        int m = 0;
        for (int i = 1; i + 1 < nk; i++) { // the first and the last key stay
            bool asked = false;
            for (int j = 0; j < n && !asked; j++) asked = frames[j] == keys[i];
            if (!asked) continue;
            vec3 mid = v3_scale(v3_add(pts[i - 1], pts[i + 1]), 0.5f);
            which[m] = keys[i];
            target[m] = v3_add(pts[i], v3_scale(v3_sub(mid, pts[i]), strength));
            m++;
        }
        anim_state_restore(s, &st);
        for (int i = 0; i < m; i++)
            if (motion_trail_move_key(s, object, bone, which[i], target[i], layer) != TRAIL_MOVE_NONE) moved++;
    } else anim_state_restore(s, &st);
    free(pts), free(which), free(target);
    return moved;
}

float trail_roughness(Scene* s, int object, int bone, int layer) {
    int keys[512];
    int nk = trail_keyed_frames(s, object, bone, layer, keys, 512);
    if (nk < 3) return 0.0f;
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!anim_state_save(s, &st)) return 0.0f;
    vec3 a = point_at(s, object, bone, keys[0]), b = point_at(s, object, bone, keys[1]);
    double sum = 0.0;
    for (int i = 2; i < nk; i++) {
        vec3 c = point_at(s, object, bone, keys[i]);
        sum += v3_len(v3_add(v3_sub(a, v3_scale(b, 2.0f)), c));
        a = b, b = c;
    }
    anim_state_restore(s, &st);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return (float)(sum / (double)(nk - 2));
}

int trail_retime(Scene* s, int object, int bone, int frame, int new_frame, int layer) {
    if (!s || object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count || s->layers[layer].lock) return frame;
    const char* name = target_bone(s, object, bone);
    Action* act = name ? anim_object_action(s, object, layer, false) : NULL;
    if (!act) return frame;
    int keys[512];
    int nk = trail_keyed_frames(s, object, bone, layer, keys, 512), at = -1;
    for (int i = 0; i < nk; i++)
        if (keys[i] == frame) at = i;
    if (at < 0) return frame;
    // between the keys before and after, never on them
    int lo = at > 0 ? keys[at - 1] + 1 : -1000000, hi = at + 1 < nk ? keys[at + 1] - 1 : 1000000;
    if (new_frame < lo) new_frame = lo;
    if (new_frame > hi) new_frame = hi;
    if (new_frame == frame) return frame;
    float d = (float)(new_frame - frame);
    for (int c = 0; c < act->curve_count; c++) {
        FCurve* fc = &act->curves[c];
        if (!is_target_curve(fc, name)) continue;
        for (int k = 0; k < fc->count; k++) {
            BezKey* key = &fc->keys[k];
            if ((int)lroundf(key->frame) != frame) continue;
            key->frame += d, key->lx += d, key->rx += d;
        }
        fcurve_sort_keep(fc);
        fcurve_handles_recalc(fc);
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return new_frame;
}

int zoetrope_frames(int frame, int count, int step, int frame_start, int frame_end, int* frames, int* offset, int cap) {
    if (count < 0) count = 0;
    if (step < 1) step = 1;
    int n = 0;
    for (int i = -count; i <= count && n < cap; i++) {
        int f = frame + i * step;
        if (f < frame_start || f > frame_end) continue;
        frames[n] = f, offset[n] = i;
        n++;
    }
    return n;
}
