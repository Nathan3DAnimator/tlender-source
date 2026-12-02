// The interface of the retarget (plan item AM11, retarget.h): the Retarget panel in an armature's Data tab, below the
// Character definition panel. The armature is the TARGET; the source is another armature object of the scene that has
// a character definition (an imported clip, another character). A live preview poses the target from the source at
// every frame without keys; "Retarget to a new layer" bakes plain keys on a new animation layer.
//
// One of the optional pose tools (rule 15.0 of the plan): the panel only exists with them on. Every action is a
// function the in-app test calls.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "pose_drag.h"
#include "pose_ref.h"
#include "pose_rigout.h"
#include "retarget.h"
#include "retarget_face.h"
#include "retarget_job.h"
#include "skeleton_lib.h"
#include "ui.h"

static struct {
    RetargetJob job;       // the source, the target of the window, the options and the frames (retarget_job.h)
    bool job_set;
    bool range_set;
    // the feet's contacts the source came with (the JSON beside a BVH): for the object contacts_object, from the
    // scene frame contacts_first on
    unsigned char* contacts;
    int contacts_object, contacts_first, contacts_count;
    // the preview
    bool preview;
    int preview_dst, preview_src, preview_frame;
    Retarget* rt;
    RetargetPlan* plan;    // the feet planned over the clip, as the bake does (RG7: the preview matches the bake)
    RetargetSourcePose sp;
    PoseSnap saved;        // the target's pose before the preview
    PoseRig rig;
    bool control;
    // "Switch the rig to FK" in the preview too (as the bake does): the rig's properties as they were, put back after
    PoseRig rig_before;
    bool switched;
    // "Compare rest": the source shown in its rest pose and the target in what the retarget makes of it
    bool compare;
    bool compare_was_rest;
    float compare_deg, compare_mean;
    int compare_role;
    // the last bake
    bool has_report;
    RetargetReport report;
    int report_layer, report_action;
    int draws;
} g_rt = { .preview_dst = -1, .preview_src = -1, .contacts_object = -1, .report_layer = -1, .report_action = -1 };

// The contacts a source object came with (copied; NULL or count 0: none).
void ui_retarget_set_contacts(int object, const unsigned char* contacts, int first_frame, int count) {
    free(g_rt.contacts);
    g_rt.contacts = NULL;
    g_rt.contacts_object = -1, g_rt.contacts_count = 0;
    if (!contacts || count <= 0) return;
    g_rt.contacts = malloc((size_t)count * 2);
    if (!g_rt.contacts) return;
    memcpy(g_rt.contacts, contacts, (size_t)count * 2);
    g_rt.contacts_object = object, g_rt.contacts_first = first_frame, g_rt.contacts_count = count;
}
// The contacts kept for an object (NULL: none).
const unsigned char* ui_retarget_contacts(int object, int* first, int* count) {
    if (!g_rt.contacts || g_rt.contacts_object != object) return NULL;
    if (first) *first = g_rt.contacts_first;
    if (count) *count = g_rt.contacts_count;
    return g_rt.contacts;
}

static void params_ensure(App* app) {
    if (!g_rt.job_set) {
        rtjob_init(&g_rt.job);
        g_rt.job_set = true;
    }
    g_rt.job.face = ui_retarget_face(app); // the window's face goes with the bake (onda RG 3)
    if (!g_rt.range_set) {
        g_rt.job.frame_start = app->scene.frame_start;
        g_rt.job.frame_end = app->scene.frame_end;
        g_rt.job.step = 1;
        g_rt.range_set = true;
    }
}

RetargetJob* ui_retarget_job(App* app) {
    params_ensure(app);
    return &g_rt.job;
}
RetargetParams* ui_retarget_params(App* app) {
    params_ensure(app);
    return &g_rt.job.params;
}
void ui_retarget_set_range(App* app, int start, int end, int step) {
    params_ensure(app);
    g_rt.job.frame_start = start, g_rt.job.frame_end = end, g_rt.job.step = step < 1 ? 1 : step;
}
int ui_retarget_panel_draw_count(void) { return g_rt.draws; }
int ui_retarget_source(void) { return g_rt.job_set ? g_rt.job.src : -1; }
const RetargetReport* ui_retarget_last_report(int* layer, int* action) {
    if (layer) *layer = g_rt.report_layer;
    if (action) *action = g_rt.report_action;
    return g_rt.has_report ? &g_rt.report : NULL;
}
void ui_retarget_set_last_report(const RetargetReport* rep, int layer, int action) {
    g_rt.has_report = rep != NULL;
    if (rep) g_rt.report = *rep;
    g_rt.report_layer = layer, g_rt.report_action = action;
}

static Armature* mapped_armature(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    Armature* a = object_armature(s, &s->objects[object]);
    return a && a->charmap && charmap_bone(a, a->charmap, CR_HIPS) >= 0 ? a : NULL;
}

// The source of the retarget: an armature object other than the target. false when it is not an armature.
bool ui_retarget_set_source(App* app, int object) {
    Scene* s = &app->scene;
    params_ensure(app);
    if (object >= 0 && (object >= s->object_count || !object_armature(s, &s->objects[object]))) return false;
    if (g_rt.preview) ui_retarget_preview(app, g_rt.preview_dst, false);
    g_rt.job.src = object;
    return true;
}

// The window's way (RG7): the side mapped by itself (a remembered map first, then the library, then the analyzer), the
// source's clip read and an RGB MoCap FBX recognized. One undo step when a map was made.
static bool remembered_map(Scene* s, int object) {
    Armature* a = object >= 0 && object < s->object_count ? object_armature(s, &s->objects[object]) : NULL;
    if (!a || mapped_armature(s, object)) return false;
    char dir[1100];
    CharMap* found = charmap_new();
    bool ok = found && ui_charmap_remember_dir(dir, sizeof dir) && charmap_remember_load(dir, a, found) && charmap_bone(a, found, CR_HIPS) >= 0;
    CharMap* m = ok ? armature_charmap_ensure(a) : NULL;
    if (m) {
        *m = *found;
        charpose_update(a, m);
    }
    charmap_free(found);
    return m != NULL;
}

bool ui_retarget_choose_source(App* app, int object) {
    params_ensure(app);
    if (g_rt.preview) ui_retarget_preview(app, g_rt.preview_dst, false);
    bool had = object < 0 || mapped_armature(&app->scene, object);
    remembered_map(&app->scene, object);
    bool ok = rtjob_set_source(&g_rt.job, &app->scene, object);
    if (ok && !had) undo_push(app, N_("Definição de personagem da origem"));
    if (ok) ui_retarget_face_source_changed(app, object);
    return ok;
}
bool ui_retarget_choose_target(App* app, int object) {
    params_ensure(app);
    if (g_rt.preview) ui_retarget_preview(app, g_rt.preview_dst, false);
    bool had = object < 0 || mapped_armature(&app->scene, object);
    remembered_map(&app->scene, object);
    bool ok = rtjob_set_target(&g_rt.job, &app->scene, object);
    // the face is the target's; a profile of the library that fits this rig is applied by itself (onda RG 3)
    ui_retarget_face_target_changed(app, ok ? g_rt.job.dst : -1);
    bool prof = ok && ui_retarget_profile_auto(app);
    if (ok && (!had || prof)) undo_push(app, prof ? N_("Aplicar perfil de retarget") : N_("Definição de personagem do destino"));
    return ok;
}

// --- The preview --------------------------------------------------------------------------------------------------------------

// What "Compare rest" measures: the source in its rest pose (T, A...) and the target in what the retarget makes of it
// should point their limbs the same way (an A-pose source puts the target in an A pose: that is the rest aligned). The
// angle between each limb of the two (joint to the next joint, each in its own armature space: both face -Y, Z up),
// over the arms and the legs: the mean and the largest.
static void compare_measure(const Armature* sa, const Armature* da) {
    static const int seg[8][2] = { { CR_UPPER_ARM_L, CR_FOREARM_L }, { CR_FOREARM_L, CR_HAND_L }, { CR_UPPER_ARM_R, CR_FOREARM_R }, { CR_FOREARM_R, CR_HAND_R },
                                   { CR_THIGH_L, CR_SHIN_L },        { CR_SHIN_L, CR_FOOT_L },     { CR_THIGH_R, CR_SHIN_R },        { CR_SHIN_R, CR_FOOT_R } };
    g_rt.compare_deg = g_rt.compare_mean = 0.0f;
    g_rt.compare_role = CR_NONE;
    int n = 0;
    for (int k = 0; k < 8; k++) {
        int s0 = charmap_bone(sa, sa->charmap, seg[k][0]), s1 = charmap_bone(sa, sa->charmap, seg[k][1]);
        int d0 = charmap_bone(da, da->charmap, seg[k][0]), d1 = charmap_bone(da, da->charmap, seg[k][1]);
        if (s0 < 0 || s1 < 0 || d0 < 0 || d1 < 0) continue;
        vec3 a = v3_sub(bone_pose_head(&sa->bones[s1]), bone_pose_head(&sa->bones[s0]));
        vec3 b = v3_sub(bone_pose_head(&da->bones[d1]), bone_pose_head(&da->bones[d0]));
        float la = v3_len(a), lb = v3_len(b);
        if (la < 1e-6f || lb < 1e-6f) continue;
        float c = (a.x * b.x + a.y * b.y + a.z * b.z) / (la * lb);
        float deg = acosf(fmaxf(-1.0f, fminf(1.0f, c))) * 180.0f / TL_PI;
        g_rt.compare_mean += deg, n++;
        if (deg > g_rt.compare_deg) g_rt.compare_deg = deg, g_rt.compare_role = seg[k][0];
    }
    if (n) g_rt.compare_mean /= (float)n;
}

static void preview_apply(App* app) {
    Scene* s = &app->scene;
    Armature* sa = mapped_armature(s, g_rt.preview_src);
    Armature* da = mapped_armature(s, g_rt.preview_dst);
    if (!sa || !da) return;
    if (g_rt.compare) {
        sa->rest_position = true;
        armature_update(sa);
    }
    float dt = s->fps > 1e-6f && g_rt.preview_frame == s->frame_current - 1 ? 1.0f / s->fps : 0.0f;
    retarget_source_pose(g_rt.rt, sa, sa->charmap, &g_rt.sp);
    if (g_rt.compare) {
        g_rt.sp.has_contact = true; // the rest: nothing held
        retarget_reset(g_rt.rt);
        dt = 0.0f;
    } else retarget_plan_frame(g_rt.plan, s->frame_current, &g_rt.sp);
    retarget_apply(g_rt.rt, &g_rt.sp, da, da->charmap, dt, NULL);
    if (g_rt.compare) compare_measure(sa, da);
    else ui_retarget_face_preview_pose(app); // the face on the posed body
    g_rt.preview_frame = s->frame_current;
    scene_update_world(s);
}

static void preview_drop(void) {
    posesnap_free(&g_rt.saved);
    retarget_free(g_rt.rt);
    retarget_plan_free(g_rt.plan);
    g_rt.rt = NULL;
    g_rt.plan = NULL;
    g_rt.preview = false;
    g_rt.compare = false;
    g_rt.preview_dst = g_rt.preview_src = -1;
}

// The live preview on or off: on, the target takes the retargeted pose of the frame shown (and of every frame the
// timeline goes to) without keys; off, the target gets back the pose it had. false when it cannot start (no source,
// no character definition on either). The scene is evaluated at its frame first (the source may have been left in
// another pose: RG7) and, in RETARGET_MODE_RGBMOCAP, the feet are planned over the job's frames as the bake plans them.
bool ui_retarget_preview(App* app, int dst_object, bool on) {
    Scene* s = &app->scene;
    params_ensure(app);
    if (!on) {
        if (!g_rt.preview) return true;
        Armature* sa = g_rt.preview_src >= 0 && g_rt.preview_src < s->object_count ? object_armature(s, &s->objects[g_rt.preview_src]) : NULL;
        if (sa && g_rt.compare) {
            sa->rest_position = g_rt.compare_was_rest;
            armature_update(sa);
        }
        ui_retarget_face_preview_stop(app); // the face first (its bones' poses from before the preview)
        Armature* da = g_rt.preview_dst >= 0 && g_rt.preview_dst < s->object_count ? object_armature(s, &s->objects[g_rt.preview_dst]) : NULL;
        if (da && g_rt.saved.count == da->bone_count) {
            if (g_rt.control) poserig_cancel(&g_rt.rig);
            if (g_rt.switched) poserig_cancel(&g_rt.rig_before); // the rig's IK/FK switches as they were
            posesnap_restore(&g_rt.saved, da);
            app_evaluate(app);
        }
        g_rt.switched = false;
        preview_drop();
        return true;
    }
    if (g_rt.preview) ui_retarget_preview(app, g_rt.preview_dst, false);
    int src = g_rt.job.src;
    Armature* da = mapped_armature(s, dst_object);
    if (!da || !mapped_armature(s, src) || src == dst_object) return false;
    g_rt.rt = retarget_new();
    if (!g_rt.rt || !retarget_bake_bind(s, src, dst_object, &g_rt.job.params, g_rt.rt) || !posesnap_take(&g_rt.saved, da)) {
        retarget_free(g_rt.rt);
        g_rt.rt = NULL;
        return false;
    }
    g_rt.control = poserig_is_control_rig(da, da->charmap);
    g_rt.switched = false;
    if (g_rt.control) {
        poserig_init(&g_rt.rig, s, dst_object);
        PoseDragHooks h = poserig_hooks(&g_rt.rig);
        retarget_set_hooks(g_rt.rt, &h);
        // each limb FK or IK as the bake will make it ("Usar o IK do rig", "Configurar rig": Delight's arms through their
        // IK were 35 degrees off what the bake gives in FK); the switches go back when the preview stops
        poserig_init(&g_rt.rig_before, s, dst_object);
        poserig_begin(&g_rt.rig_before);
        g_rt.rig.setup = &g_rt.job.rig;
        g_rt.switched = poserig_prepare(&g_rt.rig, da, da->charmap, g_rt.job.rig_to_fk) > 0;
        poserig_begin(&g_rt.rig);
    }
    // the feet planned over the clip, as the bake plans them (the scene is evaluated at each of its frames)
    RetargetBakeArgs args;
    memset(&args, 0, sizeof args);
    args.src_object = src, args.dst_object = dst_object;
    args.frame_start = g_rt.job.frame_start, args.frame_end = g_rt.job.frame_end, args.step = g_rt.job.step;
    args.params = g_rt.job.params;
    if (g_rt.contacts && g_rt.contacts_object == src)
        args.contacts = g_rt.contacts, args.contact_first = g_rt.contacts_first, args.contact_count = g_rt.contacts_count;
    g_rt.plan = retarget_plan_clip(s, &args, g_rt.rt, NULL);
    g_rt.preview = true;
    g_rt.compare = false;
    g_rt.preview_dst = dst_object, g_rt.preview_src = src;
    g_rt.preview_frame = s->frame_current - 2;
    // the source as it is at the frame shown (RG7: it could still be in the pose of another frame)
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    preview_apply(app);
    return true;
}
bool ui_retarget_preview_on(void) { return g_rt.preview; }
int ui_retarget_preview_target(void) { return g_rt.preview ? g_rt.preview_dst : -1; }
bool ui_retarget_preview_planned(void) { return g_rt.preview && g_rt.plan; }
void ui_retarget_set_rig_to_fk(bool on) { g_rt.job.rig_to_fk = on; }

// The options changed: the preview binds again (and plans again); only the adjustments per bone changed: they are
// taken as they are (a slider being dragged).
void ui_retarget_preview_refresh(App* app, bool offsets_only) {
    if (!g_rt.preview) return;
    if (offsets_only && g_rt.rt) {
        retarget_set_role_offsets(g_rt.rt, &g_rt.job.params);
        g_rt.preview_frame = app->scene.frame_current - 2;
        if (!g_rt.compare) {
            anim_evaluate_scene(&app->scene, (float)app->scene.frame_current);
            scene_update_world(&app->scene);
        }
        preview_apply(app);
        return;
    }
    bool compare = g_rt.compare;
    ui_retarget_preview(app, g_rt.preview_dst, true);
    if (compare) ui_retarget_compare_rest(app, true);
}

// "Compare rest": the source shown in its rest pose and the target in what the retarget makes of it (with the rests
// aligned: the target's own rest). Needs the preview on.
bool ui_retarget_compare_rest(App* app, bool on) {
    Scene* s = &app->scene;
    if (!g_rt.preview) return false;
    Armature* sa = mapped_armature(s, g_rt.preview_src);
    if (!sa) return false;
    if (on == g_rt.compare) return true;
    if (on) {
        g_rt.compare_was_rest = sa->rest_position;
        g_rt.compare = true;
    } else {
        g_rt.compare = false;
        sa->rest_position = g_rt.compare_was_rest;
        retarget_reset(g_rt.rt);
        anim_evaluate_scene(s, (float)s->frame_current);
        scene_update_world(s);
    }
    g_rt.preview_frame = s->frame_current - 2;
    preview_apply(app);
    return true;
}
bool ui_retarget_compare_on(void) { return g_rt.compare; }
float ui_retarget_compare_result(float* mean, int* role) {
    if (mean) *mean = g_rt.compare_mean;
    if (role) *role = g_rt.compare_role;
    return g_rt.compare_deg;
}
float ui_retarget_preview_scale(void) { return g_rt.rt ? retarget_scale(g_rt.rt) : 0.0f; }

// Every frame of the interface: the preview follows the timeline; it ends by itself when its objects are gone or lose
// their character definition.
void ui_retarget_tick(App* app) {
    ui_retarget_face_tick(app);
    if (!g_rt.preview) return;
    Scene* s = &app->scene;
    if (!mapped_armature(s, g_rt.preview_src) || !mapped_armature(s, g_rt.preview_dst)) {
        // nothing to put back safely on objects that changed under the preview: just let go
        preview_drop();
        return;
    }
    if (g_rt.preview_frame != s->frame_current) preview_apply(app);
}

// --- The source beside the target -----------------------------------------------------------------------------------------------

// Moves the source object beside the target (to the target's right on the screen, +X), far enough that the two do
// not overlap: one undo step. false when there is nothing to move.
bool ui_retarget_source_beside(App* app, int dst_object) {
    Scene* s = &app->scene;
    Armature* sa = mapped_armature(s, g_rt.job.src);
    Armature* da = mapped_armature(s, dst_object);
    if (!sa || !da || g_rt.job.src == dst_object) return false;
    float w = 0.0f;
    const Armature* both[2] = { sa, da };
    for (int k = 0; k < 2; k++) {
        float lo = 1e30f, hi = -1e30f;
        for (int b = 0; b < both[k]->bone_count; b++) {
            lo = fminf(lo, fminf(both[k]->bones[b].head.x, both[k]->bones[b].tail.x));
            hi = fmaxf(hi, fmaxf(both[k]->bones[b].head.x, both[k]->bones[b].tail.x));
        }
        if (hi > lo) w += 0.5f * (hi - lo) * (k ? s->objects[dst_object].scale.x : s->objects[g_rt.job.src].scale.x);
    }
    Object* so = &s->objects[g_rt.job.src];
    const Object* dobj = &s->objects[dst_object];
    so->loc = v3(dobj->loc.x + w * 1.2f, dobj->loc.y, so->loc.z);
    app_evaluate(app);
    undo_push(app, N_("Pôr a fonte ao lado"));
    return true;
}

// --- The test motion ----------------------------------------------------------------------------------------------------------------

#define TEST_MOTION_FRAMES 24
int ui_retarget_test_motion(App* app, int dst_object) {
    Scene* s = &app->scene;
    params_ensure(app);
    Armature* da = mapped_armature(s, dst_object);
    if (!da) {
        app_set_status(app, "%s", TR("Movimento de teste: o personagem precisa de uma definição de personagem com quadril"));
        return -1;
    }
    if (g_rt.preview) ui_retarget_preview(app, g_rt.preview_dst, false);
    // a dummy as tall as the character: the hips of the library's skeletons rest 1 m up in a 1.7 m body
    int hb = charmap_bone(da, da->charmap, CR_HIPS);
    float lo = 1e30f, hi = -1e30f, zlo = 1e30f;
    for (int b = 0; b < da->bone_count; b++) {
        lo = fminf(lo, da->bones[b].head.x), hi = fmaxf(hi, da->bones[b].head.x);
        zlo = fminf(zlo, fminf(da->bones[b].head.z, da->bones[b].tail.z));
    }
    float hip_height = da->bones[hb].head.z - zlo;
    float height = hip_height > 1e-4f ? 1.7f * hip_height : 1.7f;
    vec3 at = s->objects[dst_object].loc;
    float sx = s->objects[dst_object].scale.x;
    at.x += ((hi - lo) * 0.5f * sx + 0.76f * height / 1.7f * sx) * 1.15f;
    int o = scene_add_armature(s, at);
    if (o < 0) return -1;
    scene_rename_object(s, o, TR("Movimento de teste"));
    s->objects[o].scale = s->objects[dst_object].scale;
    Armature* a = object_armature(s, &s->objects[o]);
    CharMap* m = a && skellib_build(SKL_SOMA30, a, height) ? armature_charmap_ensure(a) : NULL;
    if (!m || !skellib_map(SKL_SOMA30, a, m)) return -1;
    int start = s->frame_start;
    for (int f = 0; f <= TEST_MOTION_FRAMES; f++) {
        skellib_test_pose(a, m, (float)f / (float)TEST_MOTION_FRAMES);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = charmap_bone(a, m, r);
            if (b >= 0) anim_key_bone(s, o, b, (float)(start + f), KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
        }
    }
    if (s->frame_end < start + TEST_MOTION_FRAMES) s->frame_end = start + TEST_MOTION_FRAMES;
    app_evaluate(app);
    ui_retarget_set_source(app, o);
    ui_retarget_preview(app, dst_object, true);
    undo_push(app, N_("Movimento de teste"));
    app_set_status(app, "%s", TR("Movimento de teste: toque a animação para ver o personagem copiar o boneco; desligue a Prévia no painel Retarget"));
    return o;
}

// --- The bake ---------------------------------------------------------------------------------------------------------------------

// Retargets the source's animation onto the target over the panel's frames and keys it on a NEW override layer named
// after the source: one undo step. Returns the frames baked (0: nothing was done; the layer is not created then).
int ui_retarget_bake(App* app, int dst_object, RetargetReport* rep) {
    int frames = ui_retarget_bake_quiet(app, dst_object, rep);
    if (!frames) return 0;
    Scene* s = &app->scene;
    app_evaluate(app);
    undo_push(app, N_("Retarget para uma camada"));
    app_set_status(app, TR("Retarget: %d quadros, %d ossos com keys na camada %s"), frames, g_rt.report.bones_keyed, s->layers[g_rt.report_layer].name);
    return frames;
}

// The same without the undo step and the status line of its own (a BVH import that retargets is one action). The
// panel and a BVH import always bake on a new layer; the Retarget window bakes where its job says (ui_retarget_window.c).
int ui_retarget_bake_quiet(App* app, int dst_object, RetargetReport* rep) {
    Scene* s = &app->scene;
    params_ensure(app);
    if (rep) memset(rep, 0, sizeof *rep);
    if (!mapped_armature(s, g_rt.job.src) || !mapped_armature(s, dst_object) || g_rt.job.src == dst_object) {
        app_set_status(app, "%s", TR("Retarget: escolha uma fonte e dê uma definição de personagem à fonte e ao alvo"));
        return 0;
    }
    if (g_rt.preview) ui_retarget_preview(app, g_rt.preview_dst, false);
    RetargetJob j = g_rt.job;
    j.dst = dst_object;
    j.bake_to = RTJ_BAKE_NEW_LAYER;
    int first = 0, count = 0;
    const unsigned char* c = ui_retarget_contacts(j.src, &first, &count);
    RetargetReport local;
    int layer = -1;
    int frames = rtjob_bake(&j, s, c, first, count, &local, &layer, NULL);
    if (!frames) {
        app_set_status(app, "%s", s->layer_count >= TL_MAX_ANIM_LAYERS ? TR("Retarget: não há mais camadas de animação livres") : TR("Retarget: nada foi feito"));
        return 0;
    }
    ui_retarget_set_last_report(&local, layer, -1);
    if (rep) *rep = local;
    return frames;
}

// --- The panel -----------------------------------------------------------------------------------------------------------------------

void ui_retarget_armature_panel(App* app, int object, Armature* a) {
    if (!posemotion_enabled() || !a) return;
    g_rt.draws++;
    if (!ui_panel_begin("retarget", TR("Retarget"), false, NULL)) {
        ui_panel_end();
        return;
    }
    Scene* s = &app->scene;
    params_ensure(app);
    igPushTextWrapPos(0.0f);
    igTextDisabled("%s", TR("Passa a animação de outro personagem para este, pelos papéis da definição de personagem."));
    igPopTextWrapPos();
    if (igButton(TR("Abrir a janela Retarget..."), V2(-1.0f, 0))) ui_retarget_window_open(app, -1, object);
    igSetItemTooltip("%s", TR("A janela com a origem e o destino lado a lado, as silhuetas dos papéis, a prévia e o assar."));
    if (g_rt.job.src >= s->object_count || g_rt.job.src == object) g_rt.job.src = -1;
    ui_prop_label(TR("Fonte"));
    igSetNextItemWidth(-1.0f);
    const char* shown = g_rt.job.src >= 0 ? s->objects[g_rt.job.src].name : TR("(nenhuma)");
    if (igBeginCombo("##rtsrc", shown, 0)) {
        if (igSelectable_Bool(TR("(nenhuma)"), g_rt.job.src < 0, 0, V2(0, 0))) ui_retarget_set_source(app, -1);
        for (int i = 0; i < s->object_count; i++) {
            if (i == object || !object_armature(s, &s->objects[i])) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, i == g_rt.job.src, 0, V2(0, 0))) ui_retarget_set_source(app, i);
            igPopID();
        }
        igEndCombo();
    }
    Armature* sa = g_rt.job.src >= 0 ? object_armature(s, &s->objects[g_rt.job.src]) : NULL;
    bool ready = sa && mapped_armature(s, g_rt.job.src) && mapped_armature(s, object);
    if (sa && !mapped_armature(s, g_rt.job.src)) {
        igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, "%s", TR("A fonte não tem definição de personagem."));
        if (igSmallButton(TR("Analisar a fonte"))) ui_charmap_analyze(app, sa, NULL);
    }
    if (!mapped_armature(s, object)) igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, "%s", TR("Este rig não tem definição de personagem (Analisar rig, acima)."));
    RetargetParams* p = &g_rt.job.params;
    bool changed = false;
    changed |= ui_prop_check(TR("Pés pelo alcance"), &p->ik_feet);
    igSetItemTooltip("%s", TR("Leva os pés aonde os pés da fonte estão, na escala deste personagem. Desligado, as pernas só copiam as rotações."));
    static const char* hands[RTH_COUNT];
    for (int i = 0; i < RTH_COUNT; i++) hands[i] = TR(retarget_hands_name(i));
    changed |= ui_prop_combo(TR("Mãos"), &p->hands, hands, RTH_COUNT);
    changed |= ui_prop_check(TR("Segurar pés em contato"), &p->foot_contact);
    igSetItemTooltip("%s", TR("Um pé parado no chão fica preso onde pisou enquanto o contato dura, para não deslizar."));
    changed |= ui_prop_check(TR("Não atravessar o chão"), &p->floor_clamp);
    changed |= ui_prop_check(TR("Dedos"), &p->fingers);
    changed |= ui_prop_check(TR("Limites das juntas"), &p->limits);
    if (changed && g_rt.preview) ui_retarget_preview(app, object, true); // bound again with the new options
    igBeginDisabled(!ready);
    bool prev = g_rt.preview && g_rt.preview_dst == object;
    if (ui_prop_check(TR("Prévia"), &prev)) ui_retarget_preview(app, object, prev);
    igSetItemTooltip("%s", TR("Mostra este personagem na pose retargetada do quadro atual, sem criar keys. Mude de quadro ou toque a animação para "
                              "ver o movimento. Desligar devolve a pose de antes."));
    igEndDisabled();
    if (igButton(TR("Prévia com movimento de teste"), V2(-1.0f, 0))) ui_retarget_test_motion(app, object);
    igBeginDisabled(!ready);
    if (igButton(TR("Pôr a fonte ao lado"), V2(-1.0f, 0))) ui_retarget_source_beside(app, object);
    igSetItemTooltip("%s", TR("Move o objeto da fonte para o lado deste personagem, para ver os dois juntos."));
    if (poserig_is_control_rig(a, a->charmap)) {
        bool use_ik = !g_rt.job.rig_to_fk;
        if (ui_prop_check(TR("Usar o IK do rig"), &use_ik)) { // the preview shows it too
            g_rt.job.rig_to_fk = !use_ik;
            ui_retarget_preview_refresh(app, false);
        }
        igSetItemTooltip("%s", TR("Desligado (o padrão): antes de gravar, os membros (e a coluna do auto-rig) que o rig tem em IK passam para FK, mantendo a pose, e todas as juntas recebem o movimento. Ligado: o movimento vai pelos controles de IK do rig (pés e mãos nos controles, joelhos e cotovelos pelo polo) e o que o rig não deixa posar fica como estava."));
    }
    ui_prop_int(TR("Início"), &g_rt.job.frame_start, 1.0f, -100000, 100000, "%d");
    ui_prop_int(TR("Fim"), &g_rt.job.frame_end, 1.0f, -100000, 100000, "%d");
    ui_prop_int(TR("Passo"), &g_rt.job.step, 0.1f, 1, 100, "%d");
    if (igButton(TR("Retargetar para uma camada nova"), V2(-1.0f, 0))) ui_retarget_bake(app, object, NULL);
    igSetItemTooltip("%s", TR("Cria uma camada de animação com o nome da fonte e grava nela keys comuns de rotação (e de posição no quadril) nos ossos "
                              "ou controles deste personagem. Dá para editar no Graph Editor, mudar o peso da camada ou apagar a camada."));
    igEndDisabled();
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    if (igButton(TR("Importar BVH..."), V2(bw, 0))) ui_bvh_import_dialog(app, object);
    igSetItemTooltip("%s", TR("Lê um clipe de captura (.bvh). Se o clipe é de outro rig, vira uma armature nova e é retargetado para este personagem "
                              "numa camada nova; se é deste rig, as keys vão direto para ele, numa camada nova. Um JSON ao lado do arquivo traz os "
                              "contatos dos pés."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Exportar BVH..."), V2(bw, 0))) ui_bvh_export_dialog(app, object);
    igSetItemTooltip("%s", TR("Grava a animação deste personagem no intervalo da cena num arquivo .bvh (centímetros, Y para cima), com um JSON ao lado."));
    if (g_rt.has_report) {
        const RetargetReport* r = &g_rt.report;
        igSeparator();
        igText(TR("Último retarget: %d quadros, %d ossos, %d curvas"), r->frames, r->bones_keyed, r->keys);
        igText(TR("Pés a %.2f mm do alvo; mãos a %.2f mm"), r->worst_foot_error * 1000.0f, r->worst_hand_error * 1000.0f);
        igText(TR("Pé segurado: %d e %d quadros; desliza %.2f cm/s"), r->contact_frames[0], r->contact_frames[1], r->foot_slide * 100.0f);
        if (r->locked_joints) {
            igPushTextWrapPos(0.0f);
            igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, TR("%d juntas que o rig não deixa posar ficaram como estavam. Passar o rig para FK libera."), r->locked_joints);
            igPopTextWrapPos();
        }
    }
    ui_panel_end();
}
