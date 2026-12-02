// The phone as a virtual camera, applied to a scene (vcam_scene.h).
#include "vcam_scene.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "animprop.h"
#include "render.h"

void vcam_session_init(VcamSession* vs, const VcamSettings* set) {
    memset(vs, 0, sizeof *vs);
    vcam_init(&vs->rig, set);
    vs->target = -1;
    vs->camera = -1;
    vs->active = true;
}

static void take_free(VcamSession* vs) {
    for (int i = 0; i < vs->take_count; i++)
        if (vs->take[i].had_action) action_free(&vs->take[i].action);
    vs->take_count = 0;
}

void vcam_session_free(VcamSession* vs) {
    take_free(vs);
    vs->rec.on = false;
}

static bool is_camera(const Scene* s, int o) { return o >= 0 && o < s->object_count && s->objects[o].type == OBJ_CAMERA; }

int vcam_session_pick(const Scene* s, const VcamSession* vs) {
    if (is_camera(s, vs->target)) return vs->target;
    return render_find_camera(s);
}

static void camera_world(const Object* o, vec3* pos, float q[4]) {
    mat4 rot;
    mat4_decompose(object_matrix(o), pos, &rot, NULL);
    quat_from_mat4(rot, q);
}

// The camera at a world placement: through the parent's matrix when it has one, its own scale kept
static void camera_place(Object* o, vec3 pos, const float q[4], float lens) {
    vec3 sc = o->scale;
    mat4 w = mat4_from_quat(q);
    w.m[12] = pos.x;
    w.m[13] = pos.y;
    w.m[14] = pos.z;
    object_set_world_matrix(o, w);
    o->scale = sc;
    if (lens > 0.0f) o->cam_lens_mm = lens;
}

static void remember(VcamSession* vs, const Scene* s, int ci) {
    for (int i = 0; i < vs->saved_count; i++)
        if (vs->saved[i].object == ci) return;
    if (vs->saved_count >= VCAM_MAX_CAMS) return;
    const Object* o = &s->objects[ci];
    VcamSaved* sv = &vs->saved[vs->saved_count++];
    sv->object = ci;
    snprintf(sv->name, sizeof sv->name, "%s", o->name);
    sv->loc = o->loc;
    sv->rot = o->rot;
    sv->scale = o->scale;
    sv->lens = o->cam_lens_mm;
    sv->focus = o->cam.focus_distance;
    sv->fstop = o->cam.fstop;
    sv->dof = o->cam.use_dof;
}

static void attach(VcamSession* vs, Scene* s, int ci, const VcamInput* in) {
    vec3 pos;
    float q[4];
    camera_world(&s->objects[ci], &pos, q);
    vcam_attach(&vs->rig, pos, q, s->objects[ci].cam_lens_mm, in && in->q_valid ? in->q : NULL);
}

int vcam_session_apply(VcamSession* vs, Scene* s, const VcamInput* in, float dt) {
    if (!vs->active) return -1;
    int ci = vcam_session_pick(s, vs);
    if (ci < 0) {
        if (vs->camera >= 0) vs->camera_serial++;
        vs->camera = -1;
        return -1;
    }
    remember(vs, s, ci); // as it was before the phone moved it (once; again after a release)
    if (ci != vs->camera || !vs->rig.attached) { // a new camera (a cut): from where it is, the phone's reference now
        attach(vs, s, ci, in);
        vs->camera = ci;
        vs->camera_serial++;
        // the phone's zoom still shows the old camera's lens until it hears of the new one: the camera keeps its own
        // lens until the phone's zoom moves after the cut
        vs->lens_hold = in ? in->lens_mm : 0.0f;
        vs->focus_hold = in ? in->focus_m : 0.0f;
        vs->fstop_hold = in ? in->fstop : 0.0f;
    }
    VcamInput use = in ? *in : (VcamInput){ 0 };
    if (vs->lens_hold > 0.0f && fabsf(use.lens_mm - vs->lens_hold) < 1e-3f) use.lens_mm = 0.0f; // not moved since
    else vs->lens_hold = 0.0f;
    if (vs->focus_hold > 0.0f && fabsf(use.focus_m - vs->focus_hold) < 1e-4f) use.focus_m = 0.0f;
    else vs->focus_hold = 0.0f;
    if (vs->fstop_hold > 0.0f && fabsf(use.fstop - vs->fstop_hold) < 1e-4f) use.fstop = 0.0f;
    else vs->fstop_hold = 0.0f;
    vec3 pos;
    float q[4], lens;
    vcam_step(&vs->rig, &use, dt, &pos, q, &lens);
    Object* o = &s->objects[ci];
    camera_place(o, pos, q, lens);
    if (use.focus_m > 0.0f) o->cam.focus_distance = clampf(use.focus_m, 0.01f, 10000.0f);
    if (use.fstop > 0.0f) o->cam.fstop = clampf(use.fstop, 0.5f, 128.0f);
    return ci;
}

void vcam_session_recenter(VcamSession* vs, Scene* s, const VcamInput* in) {
    vs->active = true;
    if (!is_camera(s, vs->camera)) {
        vs->rig.attached = false; // the next apply attaches
        return;
    }
    float q[4];
    memcpy(q, vs->rig.out_rot, sizeof q);
    vec3 pos = vs->rig.out_pos;
    float lens = vs->rig.lens;
    vcam_attach(&vs->rig, pos, q, s->objects[vs->camera].cam_lens_mm, in && in->q_valid ? in->q : NULL);
    vs->rig.lens = lens;
}

void vcam_session_toggle_dof(VcamSession* vs, Scene* s) {
    if (!is_camera(s, vs->camera)) return;
    Object* o = &s->objects[vs->camera];
    o->cam.use_dof = !o->cam.use_dof;
}

void vcam_session_release(VcamSession* vs) { vs->saved_count = 0; }

void vcam_session_cancel(VcamSession* vs, Scene* s) {
    if (vs->rec.on || vs->take_count) vcam_session_record_end(vs, s, false);
    for (int i = 0; i < vs->saved_count; i++) {
        const VcamSaved* sv = &vs->saved[i];
        if (!is_camera(s, sv->object) || strcmp(s->objects[sv->object].name, sv->name) != 0) continue;
        Object* o = &s->objects[sv->object];
        o->loc = sv->loc;
        o->rot = sv->rot;
        o->scale = sv->scale;
        o->cam_lens_mm = sv->lens;
        o->cam.focus_distance = sv->focus;
        o->cam.fstop = sv->fstop;
        o->cam.use_dof = sv->dof;
    }
    vs->saved_count = 0;
    vs->active = false;
    vs->camera = -1;
    vs->rig.attached = false;
}

// --- The take -----------------------------------------------------------------------------------------------------

bool vcam_session_recording(const VcamSession* vs) { return vs->rec.on; }

void vcam_session_record_begin(VcamSession* vs, Scene* s) {
    take_free(vs);
    vs->err[0] = 0;
    vs->take_layer = s->layer_active;
    vcam_record_begin(&vs->rec, s->frame_current);
}

static const char* const k_take_props[VCAM_TAKE_PROPS] = { "data.lens", "data.dof.focus_distance", "data.dof.aperture_fstop",
                                                            "data.dof.use_dof" };

static bool prop_ref(Scene* s, int ci, int k, AnimPropRef* r) { return animprop_resolve(s, ci, k_take_props[k], r); }

static VcamTakeCam* take_cam(VcamSession* vs, Scene* s, int ci) {
    for (int i = 0; i < vs->take_count; i++)
        if (vs->take[i].object == ci) return &vs->take[i];
    if (vs->take_count >= VCAM_MAX_CAMS) return NULL;
    VcamTakeCam* tc = &vs->take[vs->take_count];
    memset(tc, 0, sizeof *tc);
    tc->object = ci;
    tc->layer = vs->take_layer;
    const Action* a = anim_object_action(s, ci, tc->layer, false);
    if (a) {
        if (!action_copy(&tc->action, a)) return NULL; // no memory: not keyed (the cancel could not undo it)
        tc->had_action = true;
    }
    tc->first_frame = tc->prev_frame = s->frame_current;
    for (int k = 0; k < VCAM_TAKE_PROPS; k++) {
        AnimPropRef r;
        tc->first[k] = prop_ref(s, ci, k, &r) ? animprop_get(&r) : 0.0f;
        tc->keyed[k] = (animprop_state(s, ci, k_take_props[k], 1, -1, (float)s->frame_current, tc->layer) & APS_ANIMATED) != 0;
    }
    vs->take_count++;
    return tc;
}

int vcam_session_record_tick(VcamSession* vs, Scene* s, bool playing) {
    int r = vcam_record_frame(&vs->rec, s->frame_current, playing);
    if (r != VCAM_REC_KEY) return r;
    int ci = vs->camera;
    if (!is_camera(s, ci)) return VCAM_REC_SKIP;
    VcamTakeCam* tc = take_cam(vs, s, ci);
    if (!tc) return VCAM_REC_SKIP;
    float frame = (float)s->frame_current;
    int k = anim_key_object(s, ci, frame, KEY_LOC | KEY_ROT, tc->layer, 0);
    if (k == -1 || k == -2) {
        snprintf(vs->err, sizeof vs->err, "%s", k == -1 ? "locked" : "weight");
        vs->rec.on = false;
        return VCAM_REC_END;
    }
    for (int p = 0; p < VCAM_TAKE_PROPS; p++) {
        AnimPropRef r;
        if (!prop_ref(s, ci, p, &r)) continue;
        float now = animprop_get(&r);
        const char* path = k_take_props[p];
        if (!tc->keyed[p] && fabsf(now - tc->first[p]) > 1e-4f) {
            // the phone changed it: the old value is keyed on the camera's first frame in the take and on the frame
            // before the change (else the frames before it would take the new value, or slide toward it)
            animprop_set(s, &r, tc->first[p]);
            animprop_key(s, ci, path, 1, -1, (float)tc->first_frame, tc->layer);
            if (tc->prev_frame != tc->first_frame) animprop_key(s, ci, path, 1, -1, (float)tc->prev_frame, tc->layer);
            animprop_set(s, &r, now);
            tc->keyed[p] = true;
        }
        if (tc->keyed[p]) animprop_key(s, ci, path, 1, -1, frame, tc->layer);
    }
    tc->prev_frame = s->frame_current;
    return VCAM_REC_KEY;
}

void vcam_session_record_end(VcamSession* vs, Scene* s, bool keep) {
    vs->rec.on = false;
    if (!keep) {
        for (int i = 0; i < vs->take_count; i++) {
            VcamTakeCam* tc = &vs->take[i];
            if (!is_camera(s, tc->object)) continue;
            Object* o = &s->objects[tc->object];
            int idx = tc->layer >= 0 && tc->layer < TL_MAX_ANIM_LAYERS ? o->layer_action[tc->layer] : -1;
            Action* a = idx >= 0 ? scene_action(s, idx) : NULL;
            if (tc->had_action && a) { // its curves as they were
                uint32_t rev = a->revision;
                action_free(a);
                *a = tc->action; // the copy's memory moves in
                a->revision = rev + 1;
                tc->had_action = false;
            } else if (!tc->had_action && a) { // the take made it: gone again
                if (scene_action_users(s, idx) <= 1) scene_remove_action(s, idx);
                else {
                    while (a->curve_count) action_remove_curve(a, a->curve_count - 1);
                    action_touch(a);
                }
            }
        }
    }
    take_free(vs);
}
