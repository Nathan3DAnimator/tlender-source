// Retarget on a scene (retarget.h, plan item AM11): the source object's animation retargeted onto the target object
// over a range of frames and keyed on an animation layer, as plain keys.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "platform.h"
#include "pose_rigout.h"
#include "retarget.h"

bool retarget_bake_bind(Scene* s, int src_object, int dst_object, const RetargetParams* p, Retarget* rt) {
    if (!s || !rt || src_object < 0 || src_object >= s->object_count || dst_object < 0 || dst_object >= s->object_count || src_object == dst_object) return false;
    Armature* sa = object_armature(s, &s->objects[src_object]);
    Armature* da = object_armature(s, &s->objects[dst_object]);
    if (!sa || !da || sa == da || !sa->charmap || !da->charmap) return false;
    return retarget_bind(rt, sa, sa->charmap, da, da->charmap, p);
}

// The feet's contacts the source's own action carries (custom properties keyed on the armature object, as an importer
// or the mocap writes them: ["contact_L"] / ["contact_R"], or "contact.L", "foot_contact_L"): true when it has them.
static bool action_contacts(const Scene* s, int obj, float frame, bool out[2]) {
    static const char* const NAMES[2][3] = { { "[\"contact_L\"]", "[\"contact.L\"]", "[\"foot_contact_L\"]" },
                                             { "[\"contact_R\"]", "[\"contact.R\"]", "[\"foot_contact_R\"]" } };
    bool found[2] = { false, false };
    const Object* o = &s->objects[obj];
    for (int l = 0; l < TL_MAX_ANIM_LAYERS && l < s->layer_count; l++) {
        int ai = o->layer_action[l];
        if (ai < 0 || ai >= s->action_cap) continue;
        for (int side = 0; side < 2; side++)
            for (int k = 0; k < 3 && !found[side]; k++) {
                const FCurve* c = action_find_curve_c(&s->actions[ai], "", CH_PROP, NAMES[side][k]);
                if (c && c->count > 0) out[side] = fcurve_eval(c, frame) > 0.5f, found[side] = true;
            }
    }
    return found[0] && found[1];
}

// A frame's contacts: given by the caller, else carried by the source's action, else detected (low and slow).
static void frame_contacts(const Scene* s, const RetargetBakeArgs* args, const Retarget* rt, int frame, const RetargetSourcePose* sp, vec3 prev[2],
                           bool first, float dt, bool* given, bool out[2]) {
    int ci = frame - args->contact_first;
    *given = true;
    if (args->contacts && ci >= 0 && ci < args->contact_count) out[0] = args->contacts[2 * ci] != 0, out[1] = args->contacts[2 * ci + 1] != 0;
    else if (!action_contacts(s, args->src_object, (float)frame, out)) {
        *given = false;
        for (int side = 0; side < 2; side++) {
            vec3 p = sp->pos[side ? CR_FOOT_R : CR_FOOT_L];
            out[side] = !first && retarget_detect_contact(rt, side, p, prev[side], dt);
        }
    }
    for (int side = 0; side < 2; side++) prev[side] = sp->pos[side ? CR_FOOT_R : CR_FOOT_L];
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

// --- The plan of a clip (retarget.h) ------------------------------------------------------------------------------------------------

struct RetargetPlan {
    int first, step, frames;
    unsigned char* contact; // two per frame
    unsigned char* planned; // two per frame
    vec3* offset;           // two per frame
};

void retarget_plan_free(RetargetPlan* plan) {
    if (!plan) return;
    free(plan->contact), free(plan->planned), free(plan->offset);
    free(plan);
}

RetargetPlan* retarget_plan_clip(Scene* s, const RetargetBakeArgs* args, Retarget* rt, double* spent_s) {
    if (!s || !args || !rt || args->frame_end < args->frame_start) return NULL;
    const RetargetParams* p = &args->params;
    if (p->mode != RETARGET_MODE_RGBMOCAP || !p->ik_feet || !p->foot_contact || p->in_place) return NULL;
    if (args->src_object < 0 || args->src_object >= s->object_count || args->dst_object < 0 || args->dst_object >= s->object_count) return NULL;
    Armature* sa = object_armature(s, &s->objects[args->src_object]);
    Armature* da = object_armature(s, &s->objects[args->dst_object]);
    if (!sa || !da || !sa->charmap || !da->charmap) return NULL;
    int step = args->step < 1 ? 1 : args->step, frames = (args->frame_end - args->frame_start) / step + 1;
    float dt = s->fps > 1e-6f ? (float)step / s->fps : 0.0f;
    RetargetPlan* plan = calloc(1, sizeof *plan);
    RetargetFootSample* samples = malloc(sizeof *samples * 2 * (size_t)frames);
    RetargetSourcePose* sp = malloc(sizeof *sp);
    if (plan) {
        plan->first = args->frame_start, plan->step = step, plan->frames = frames;
        plan->contact = calloc((size_t)frames * 2, 1), plan->planned = calloc((size_t)frames * 2, 1);
        plan->offset = calloc((size_t)frames * 2, sizeof *plan->offset);
    }
    if (!plan || !samples || !sp || !plan->contact || !plan->planned || !plan->offset) {
        retarget_plan_free(plan);
        free(samples), free(sp);
        return NULL;
    }
    double spent = 0.0;
    vec3 prev[2] = { v3(0, 0, 0), v3(0, 0, 0) };
    // The clip's floor first: the lowest ankles of the take (the 5th percentile over both feet, less each ankle's height
    // at rest). Off the rest floor by more than 1 cm, the whole clip is lowered (or raised) onto it on every frame
    // (retarget_set_source_lift) before the feet are planned.
    retarget_set_source_lift(rt, 0.0f);
    if (frames > 8) {
        float* low = malloc(sizeof *low * 2 * (size_t)frames);
        int n = 0;
        for (int fi = 0; low && fi < frames; fi++) {
            anim_evaluate_scene(s, (float)(args->frame_start + fi * step));
            scene_update_world(s);
            retarget_source_pose(rt, sa, sa->charmap, sp);
            for (int side = 0; side < 2; side++)
                if (sp->has[side ? CR_FOOT_R : CR_FOOT_L]) low[n++] = sp->pos[side ? CR_FOOT_R : CR_FOOT_L].z - retarget_source_ankle(rt, side);
        }
        if (low && n > 8) {
            for (int i = 1; i < n; i++) { // insertion sort (a few thousand values)
                float v = low[i];
                int j = i - 1;
                while (j >= 0 && low[j] > v) low[j + 1] = low[j], j--;
                low[j + 1] = v;
            }
            float lift = low[n / 20] - retarget_source_floor(rt); // the 5th percentile: a stray frame under the floor does not set it
            if (fabsf(lift) > 0.01f) retarget_set_source_lift(rt, lift);
        }
        free(low);
    }
    // the source's ankles of every frame, and which frames had their contacts given: the detected ones are found again
    // below against the clip's own floor
    vec3* feet = malloc(sizeof *feet * 2 * (size_t)frames);
    unsigned char* detected = calloc((size_t)frames, 1);
    for (int fi = 0; fi < frames; fi++) {
        int frame = args->frame_start + fi * step;
        anim_evaluate_scene(s, (float)frame);
        scene_update_world(s);
        double t1 = tl_time_seconds();
        retarget_source_pose(rt, sa, sa->charmap, sp);
        bool c[2], given;
        frame_contacts(s, args, rt, frame, sp, prev, fi == 0, dt, &given, c);
        plan->contact[2 * fi] = c[0], plan->contact[2 * fi + 1] = c[1];
        if (feet) feet[2 * fi] = sp->pos[CR_FOOT_L], feet[2 * fi + 1] = sp->pos[CR_FOOT_R];
        if (detected) detected[fi] = !given;
        if (!retarget_foot_sample(rt, sp, da, da->charmap, &samples[2 * fi])) memset(&samples[2 * fi], 0, 2 * sizeof *samples);
        spent += tl_time_seconds() - t1;
    }
    if (feet && detected && frames > 8) {
        {
            // Detected again over the clip: a foot enters a stance under the limits and leaves it only past looser ones
            // (1.5 x the height, 2 x the speed); then a gap of a few frames between two stances where the foot hardly
            // moved (under 5% of the hip height) is closed. A video's mocap foot creeps along the floor near the speed
            // limit: its stance broke and started again a little further, and each new start pulled the character's
            // foot there (25 cm over 12 frames on the user's take).
            float hip = retarget_source_hip_height(rt);
            for (int side = 0; side < 2; side++) {
                bool held = false;
                for (int fi = 1; fi < frames; fi++) {
                    if (!detected[fi]) {
                        held = plan->contact[2 * fi + side] != 0;
                        continue;
                    }
                    vec3 now = feet[2 * fi + side], was = feet[2 * (fi - 1) + side];
                    held = held ? retarget_detect_contact_ex(rt, side, now, was, dt, 1.5f, 2.0f) : retarget_detect_contact(rt, side, now, was, dt);
                    plan->contact[2 * fi + side] = held ? 1 : 0;
                }
                // the first frame has no frame before it to be detected with: it takes the second's (else it alone stood
                // without the held feet, the hips 3 cm off the next frame)
                if (detected[0] && frames > 1) plan->contact[side] = plan->contact[2 + side];
                for (int fi = 1; fi < frames; fi++) { // the short gaps
                    if (plan->contact[2 * fi + side] || !plan->contact[2 * (fi - 1) + side] || !detected[fi]) continue;
                    int end = fi;
                    while (end < frames && !plan->contact[2 * end + side] && end - fi < 6) end++;
                    if (end >= frames || !plan->contact[2 * end + side]) continue;
                    vec3 d = v3_sub(feet[2 * end + side], feet[2 * (fi - 1) + side]);
                    if (sqrtf(d.x * d.x + d.y * d.y) > 0.05f * hip) continue;
                    for (int q = fi; q < end; q++) plan->contact[2 * q + side] = 1;
                    fi = end;
                }
            }
        }
    }
    free(feet), free(detected);
    retarget_plan_feet(samples, plan->contact, NULL, frames, dt > 1e-6f ? 1.0f / dt : 30.0f, plan->planned, plan->offset);
    retarget_reset(rt);
    free(samples), free(sp);
    if (spent_s) *spent_s += spent;
    return plan;
}

bool retarget_plan_frame(const RetargetPlan* plan, int frame, RetargetSourcePose* sp) {
    if (!plan || !sp || frame < plan->first || (frame - plan->first) % plan->step) return false;
    int fi = (frame - plan->first) / plan->step;
    if (fi >= plan->frames) return false;
    sp->has_contact = sp->has_plan = true;
    for (int side = 0; side < 2; side++)
        sp->contact[side] = plan->contact[2 * fi + side] != 0, sp->planned[side] = plan->planned[2 * fi + side] != 0,
        sp->plan_offset[side] = plan->offset[2 * fi + side];
    return true;
}

int retarget_bake(Scene* s, const RetargetBakeArgs* args, RetargetReport* rep) {
    RetargetReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    if (!s || !args || args->layer < 0 || args->layer >= s->layer_count || s->layers[args->layer].lock || args->frame_end < args->frame_start) return 0;
    Retarget* rt = retarget_new();
    if (!rt) return 0;
    double t0 = tl_time_seconds();
    if (!retarget_bake_bind(s, args->src_object, args->dst_object, &args->params, rt)) {
        retarget_free(rt);
        return 0;
    }
    double spent = tl_time_seconds() - t0;
    Armature* sa = object_armature(s, &s->objects[args->src_object]);
    Armature* da = object_armature(s, &s->objects[args->dst_object]);
    const CharMap* sm = sa->charmap;
    const CharMap* dm = da->charmap;
    PoseRig rig;
    bool control = !args->skeleton_only && poserig_is_control_rig(da, dm);
    if (control) {
        poserig_init(&rig, s, args->dst_object);
        PoseDragHooks h = poserig_hooks(&rig);
        retarget_set_hooks(rt, &h);
        if (args->rig_setup) {
            rig.setup = args->rig_setup;
            poserig_prepare(&rig, da, dm, args->rig_to_fk);
        } else if (args->rig_to_fk) poserig_limbs_to_fk(&rig, da, dm);
        poserig_begin(&rig);
    }
    int step = args->step < 1 ? 1 : args->step, frames = (args->frame_end - args->frame_start) / step + 1, nb = da->bone_count;
    float dt = s->fps > 1e-6f ? (float)step / s->fps : 0.0f;
    float* rec = malloc(sizeof *rec * 10 * (size_t)nb * (size_t)frames);
    unsigned char* touched = calloc((size_t)nb + 1, 1);
    unsigned char* moved = calloc((size_t)nb + 1, 1);
    unsigned char* rested = calloc((size_t)nb + 1, 1); // put back to rest by the retarget (retarget_rest_between_joints)
    int* list = malloc(sizeof *list * ((size_t)nb + 1));
    bool* mv = malloc(sizeof *mv * ((size_t)nb + 1));
    mat4* want = malloc(sizeof *want * ((size_t)nb + 1));       // the poses the retarget gave, without the constraints
    unsigned char* posed = calloc((size_t)nb + 1, 1);           // the bones it posed this frame
    RetargetSourcePose* sp = malloc(sizeof *sp);
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!rec || !touched || !moved || !rested || !list || !mv || !sp || !want || !posed || !anim_state_save(s, &st)) {
        free(rec), free(touched), free(moved), free(rested), free(list), free(mv), free(sp), free(want), free(posed);
        retarget_free(rt);
        return 0;
    }
    // what the file left posed between the joints goes back to rest (retarget_apply does it on every frame, the plan
    // below already): those bones get keys at rest too, even a control rig's inner ones, or the old values come back
    // when the bake ends (an old action's location keys on Delight's thighs)
    anim_evaluate_scene(s, (float)args->frame_start);
    retarget_rest_between_joints(da, dm, rested);
    for (int b = 0; b < nb; b++)
        if (rested[b]) touched[b] = moved[b] = 1;
    // RETARGET_MODE_RGBMOCAP: the feet planned over the whole clip first (retarget_plan_feet), on the contacts of the
    // whole clip; without memory for it, frame by frame
    RetargetPlan* plan = retarget_plan_clip(s, args, rt, &spent);
    PoseSnap snap;
    memset(&snap, 0, sizeof snap);
    vec3 prev_foot[2] = { v3(0, 0, 0), v3(0, 0, 0) }, prev_src[2] = { v3(0, 0, 0), v3(0, 0, 0) };
    bool prev_held[2] = { false, false };
    double mean_sum = 0.0;
    // record first (keying changes the curves the later frames read), then key
    for (int fi = 0; fi < frames; fi++) {
        int frame = args->frame_start + fi * step;
        anim_evaluate_scene(s, (float)frame);
        scene_update_world(s);
        posesnap_take(&snap, da);
        double t1 = tl_time_seconds();
        retarget_source_pose(rt, sa, sm, sp);
        if (!retarget_plan_frame(plan, frame, sp)) {
            bool c[2], given;
            frame_contacts(s, args, rt, frame, sp, prev_src, fi == 0, dt, &given, c);
            if (given) sp->has_contact = true, sp->contact[0] = c[0], sp->contact[1] = c[1];
        }
        RetargetResult res;
        retarget_apply(rt, sp, da, dm, fi ? dt : 0.0f, &res);
        spent += tl_time_seconds() - t1;
        int changed = posesnap_changed(&snap, da, list, mv, nb);
        for (int k = 0; k < changed && k < nb; k++) {
            // on a control rig only the controls get keys: the rig's own evaluation writes on its inner bones (a bone
            // put back to rest also: an old action's value on it would come back)
            if (control && !poserig_keyable(da, list[k], false)) continue;
            touched[list[k]] = 1;
            if (mv[k]) moved[list[k]] = 1;
        }
        // a bone it posed that also copies another bone's rotation (a finger joint copying a curl control or the joint
        // before it): its channels corrected so that the rig, with its constraints, shows the pose the retarget gave
        if (changed > 0) { // on a control rig only the bones that get keys (the rig moves its inner ones itself)
            memset(posed, 0, (size_t)nb);
            for (int k = 0; k < changed && k < nb; k++)
                if (!control || poserig_keyable(da, list[k], false)) posed[list[k]] = 1;
            armature_update_fk(da, want);
            poserig_match_constrained(s, da, posed, want);
        }
        for (int b = 0; b < nb; b++) {
            float* v = &rec[((size_t)fi * (size_t)nb + (size_t)b) * 10];
            channels_get(&da->bones[b], v);
            // the quaternion on the side of the last frame's (keys between them turn the short way)
            const float* last = fi ? v - 10 * (size_t)nb : NULL;
            if (last && v[3] * last[3] + v[4] * last[4] + v[5] * last[5] + v[6] * last[6] < 0.0f)
                for (int k = 3; k < 7; k++) v[k] = -v[k];
        }
        // what the frame gave
        rep->roles = res.roles, rep->chain_bones = res.chain_bones;
        if (res.limited_bones > rep->limited_bones) rep->limited_bones = res.limited_bones;
        if (res.limited_bones > 0) rep->limited_frames++;
        float mean = 0.0f, worst = retarget_position_error(rt, sp, da, dm, NULL, &mean);
        rep->worst_position_error = fmaxf(rep->worst_position_error, worst);
        mean_sum += mean;
        for (int side = 0; side < 2; side++) {
            rep->worst_foot_error = fmaxf(rep->worst_foot_error, res.foot_error[side]);
            rep->worst_hand_error = fmaxf(rep->worst_hand_error, res.hand_error[side]);
            int fb = charmap_bone(da, dm, side ? CR_FOOT_R : CR_FOOT_L);
            vec3 p = fb >= 0 ? bone_pose_head(&da->bones[fb]) : v3(0, 0, 0);
            if (res.contact[side]) {
                rep->contact_frames[side]++;
                if (prev_held[side] && dt > 0.0f) {
                    float slide = sqrtf((p.x - prev_foot[side].x) * (p.x - prev_foot[side].x) + (p.y - prev_foot[side].y) * (p.y - prev_foot[side].y)) / dt;
                    rep->foot_slide = fmaxf(rep->foot_slide, slide);
                }
            }
            prev_held[side] = res.contact[side];
            prev_foot[side] = p;
        }
    }
    posesnap_free(&snap);
    if (control) rep->locked_joints = rig.locked, rep->ik_limbs = rig.ik_limbs;
    for (int b = 0; b < nb; b++) rep->bones_keyed += touched[b];
    for (int fi = 0; fi < frames; fi++) {
        int frame = args->frame_start + fi * step;
        anim_evaluate_scene(s, (float)frame); // the bones the retarget does not pose and the layers below, as they are at the frame
        for (int b = 0; b < nb; b++) {
            if (!touched[b]) continue;
            channels_set(&da->bones[b], &rec[((size_t)fi * (size_t)nb + (size_t)b) * 10]);
            int keyed = anim_key_bone(s, args->dst_object, b, (float)frame, KEY_ROT | (moved[b] ? KEY_LOC : 0), args->layer, 0);
            if (keyed > 0) rep->keys += keyed;
        }
    }
    rep->frames = frames;
    rep->mean_position_error = frames ? (float)(mean_sum / (double)frames) : 0.0f;
    rep->ms_per_frame = frames ? spent * 1000.0 / (double)frames : 0.0;
    free(rec), free(touched), free(moved), free(rested), free(list), free(mv), free(sp), free(want), free(posed);
    retarget_plan_free(plan);
    retarget_free(rt);
    anim_state_restore(s, &st);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return frames;
}
