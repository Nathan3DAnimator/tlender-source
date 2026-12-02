// Animation operators of the app: frames and playback, keys on the active layer, layer operations, pose tools
// (copy / paste flipped, pose library, breakdowner / push / relax, mirror selection, IK/FK switch, visual transform,
// bake), the AnimGraph's live preview and the motion paths of the viewport.
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "animgraph.h"
#include "app.h"
#include "armature_mirror.h"
#include "animtools.h"
#include "app_animtl.h"
#include "gpencil_timeline.h"
#include "hair_dynamics.h"
#include "platform.h"
#include "sim.h"
#include "shots.h"
#include "render.h"
#include "app_audio.h"

// ---------------------------------------------------------------------------
// Frames and playback
// ---------------------------------------------------------------------------

static void play_range(const Scene* s, int* a, int* b) {
    *a = s->use_preview ? s->preview_start : s->frame_start;
    *b = s->use_preview ? s->preview_end : s->frame_end;
    if (*b < *a) *b = *a;
}

void app_set_frame(App* app, int frame) {
    Scene* s = &app->scene;
    if (app->view.modal != MODAL_NONE || app->pose_slider) return; // the transform in progress owns the objects
    if (frame < s->frame_start) frame = s->frame_start;
    if (frame > s->frame_end) frame = s->frame_end;
    scene_hair_catch_up(s, frame); // the hair dynamics reach the frame as by playing (the frames between evaluated)
    sim_catch_up(s, frame);        // and every simulation (sim.h)
    s->frame_current = frame;
    double t0 = tl_time_seconds();
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    app->eval_pending = true; // the deformations follow in app_evaluate, before this frame is drawn
    app->eval_ms_acc += (tl_time_seconds() - t0) * 1000.0;
}

void app_anim_changed(App* app) {
    anim_evaluate_scene(&app->scene, (float)app->scene.frame_current);
    scene_update_world(&app->scene);
}

void app_toggle_play(App* app) {
    Scene* s = &app->scene;
    app->playing = !app->playing;
    app->play_last_time = tl_time_seconds();
    app->play_accum = 0.0;
    if (app->play_dir == 0) app->play_dir = 1;
    int a, b;
    play_range(s, &a, &b);
    if (app->playing && (s->frame_current >= b || s->frame_current < a)) app_set_frame(app, a);
}

// The live AnimGraph's parameters as keys on the current frame (Record while playing).
static void record_graph_params(App* app) {
    Scene* s = &app->scene;
    int o = app->ag_live_object;
    if (!app->ag_record || o < 0 || o >= s->object_count) return;
    AnimGraph* g = scene_graph(s, s->objects[o].anim_graph);
    if (!g) return;
    for (int p = 0; p < g->param_count; p++)
        anim_key_prop(s, o, "", g->params[p].name, animgraph_param_value(s, o, p), (float)s->frame_current, s->layer_active);
}

void app_anim_tick(App* app) {
    Scene* s = &app->scene;
    static double live_last;
    double now = tl_time_seconds();
    // Live AnimGraph preview: the graph runs in real time whatever the timeline does.
    if (app->ag_live_object >= 0) {
        if (app->ag_live_object >= s->object_count || !s->objects[app->ag_live_object].anim_graph_on) {
            app->ag_live_object = -1;
        } else {
            double dt = live_last > 0.0 ? now - live_last : 0.0;
            animgraph_live_tick(s, app->ag_live_object, dt * (app->play_speed > 0.0f ? app->play_speed : 1.0f));
            scene_update_world(s);
        }
    }
    live_last = now;
    if (!app->playing) return;
    if (app->view.modal != MODAL_NONE || app->anim_render || app->pose_slider) {
        app->playing = false;
        return;
    }
    float speed = app->play_speed > 0.0f ? app->play_speed : 1.0f;
    // Sync to Audio (Blender's AV-sync): the frame is the one the sound plays now (frames drop to keep up with it)
    double heard = 0.0;
    bool av = app_audio_sync_frame(app, &heard);
    int steps;
    if (av) {
        app->play_last_time = now;
        app->play_accum = 0.0;
        steps = (int)floor(heard + 1e-6) - s->frame_current;
    } else {
        app->play_accum += (now - app->play_last_time) * (s->fps > 0.0f ? s->fps : 24.0f) * speed;
        app->play_last_time = now;
        steps = (int)app->play_accum;
    }
    if (steps <= 0) return;
    // Play Every Frame: the scene's setting when it has one (a choice made in another file stayed on and slowed Sync to
    // Audio down); without a sequencer, the session's
    bool sync_audio = s->seq && s->seq->sync == SEQ_SYNC_AUDIO;
    bool every = (s->seq ? s->seq->sync == SEQ_SYNC_NONE : app->play_every_frame) && !av;
    // Frame Dropping: a simulation that still has to compute the next frame plays every frame (skipping frames would make
    // it simulate them all at once, slower still). Sync to Audio keeps the clock whatever the scene costs: the timeline
    // runs at the scene's frame rate even when the program draws fewer frames per second
    for (int t = 0; t < sim_type_count() && !every && !sync_audio && steps > 1; t++) {
        const SimType* st = sim_type_at(t);
        int n = st->count && st->frame_states ? st->count(s) : 0;
        for (int i = 0; i < n && !every; i++) {
            uint8_t fs = SIM_FRAME_NONE;
            st->frame_states(s, i, s->frame_current + 1, 1, &fs);
            every = fs == SIM_FRAME_NONE;
        }
    }
    if (every) { // every frame is shown, even when the scene is slower than real time
        steps = 1;
        app->play_accum = fmin(app->play_accum - 1.0, 1.0);
    } else {
        app->play_accum -= steps;
    }
    int a, b;
    play_range(s, &a, &b);
    int length = b - a + 1;
    int f = s->frame_current;
    for (int k = 0; k < steps; k++) {
        f += app->play_mode == PLAY_PINGPONG ? app->play_dir : 1;
        if (f > b) {
            if (app->play_mode == PLAY_ONCE) {
                f = b;
                app->playing = false;
                break;
            }
            if (app->play_mode == PLAY_PINGPONG) {
                app->play_dir = -1;
                f = b - 1 >= a ? b - 1 : a;
            } else {
                f = a + (f - a) % (length > 0 ? length : 1);
            }
        } else if (f < a) {
            app->play_dir = 1;
            f = a + 1 <= b ? a + 1 : b;
        }
    }
    app_set_frame(app, f);
    if (av) app_audio_synced(f == (int)floor(heard + 1e-6) ? f : INT_MIN); // a wrap: the sound goes to the start
    record_graph_params(app);
}

// ---------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------

AnimFilter app_anim_filter(const App* app) {
    AnimFilter f = anim_filter_timeline(&app->scene);
    if (app->mode == MODE_POSE && app->edit_object >= 0) f.object = app->edit_object; // the posed armature's bones
    if (app->scene.keys_no_selonly) { // Only Keyframes from Selected Channels off: every object (and bone)
        f.selected_only = false;
        f.all_bones = true;
        f.object = -1;
    }
    return f;
}

static const char* layer_suffix(const App* app, char* buf, size_t cap) {
    const Scene* s = &app->scene;
    if (s->layer_active <= 0) buf[0] = '\0';
    else snprintf(buf, cap, " [%s]", s->layers[s->layer_active].name);
    return buf;
}

static bool key_result(App* app, int r, int* count) {
    if (r == -1) {
        app_set_status(app, TR("A camada '%s' está travada"), app->scene.layers[app->scene.layer_active].name);
        return false;
    }
    if (r == -2) {
        app_set_status(app, TR("A camada '%s' tem peso 0 neste quadro"), app->scene.layers[app->scene.layer_active].name);
        return false;
    }
    if (r > 0) (*count)++;
    return true;
}

void app_insert_keyframe_channels(App* app, int channels) {
    Scene* s = &app->scene;
    int count = 0;
    float frame = (float)s->frame_current;
    char suffix[96];
    Armature* pa = app_pose_armature(app);
    if (pa) {
        for (int b = 0; b < pa->bone_count; b++) {
            if (!app_pose_bone_keyed(app, pa, b)) continue; // X mirror: the pairs of the selected bones too
            if (!key_result(app, anim_key_bone(s, app->edit_object, b, frame, channels, s->layer_active, 0), &count)) return;
            app_keying_groups_after_key(app, app->edit_object, pa->bones[b].name, 0); // MotionBuilder's keying groups
        }
        if (count) {
            undo_push(app, N_("Inserir keyframe"));
            app_set_status(app, TR("Keyframe inserido no quadro %d (%d osso(s))%s"), s->frame_current, count,
                           layer_suffix(app, suffix, sizeof suffix));
        } else {
            app_set_status(app, TR("Selecione ossos para inserir keyframes"));
        }
        return;
    }
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        if (!key_result(app, anim_key_object(s, i, frame, channels, s->layer_active, 0), &count)) return;
        app_keying_groups_after_key(app, i, "", 0);
    }
    if (count) {
        undo_push(app, N_("Inserir keyframe"));
        app_set_status(app, TR("Keyframe inserido no quadro %d (%d objeto(s))%s"), s->frame_current, count,
                       layer_suffix(app, suffix, sizeof suffix));
    } else {
        app_set_status(app, TR("Selecione objetos para inserir keyframes"));
    }
}

void app_insert_keyframe(App* app) { app_insert_keyframe_channels(app, KEY_ALL); }

void app_delete_keyframe(App* app) {
    Scene* s = &app->scene;
    int count = 0;
    float frame = (float)s->frame_current;
    Armature* pa = app_pose_armature(app);
    if (pa) {
        for (int b = 0; b < pa->bone_count; b++)
            if (app_pose_bone_keyed(app, pa, b)) count += anim_unkey_bone(s, app->edit_object, b, frame, s->layer_active);
    } else {
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].selected) count += anim_unkey_object(s, i, frame, s->layer_active);
    }
    if (count) {
        app_anim_changed(app);
        undo_push(app, N_("Remover keyframe"));
        app_set_status(app, TR("Keyframe removido no quadro %d"), s->frame_current);
    } else {
        app_set_status(app, TR("Nenhum keyframe no quadro %d"), s->frame_current);
    }
}

void app_jump_key(App* app, int dir) {
    AnimFilter f = app_anim_filter(app);
    for (int pass = 0; pass < 2; pass++) {
        float fr = 0, gp = 0, now = (float)app->scene.frame_current;
        bool a = anim_adjacent_key(&app->scene, &f, now, dir, &fr);
        bool b = gp_anim_adjacent_key(&app->scene, &f, now, dir, &gp); // Grease Pencil keyframes
        if (b && (!a || (dir > 0 ? gp < fr : gp > fr))) fr = gp;
        if (a || b) {
            app_set_frame(app, (int)lroundf(fr));
            return;
        }
        f.selected_only = false; // nothing selected is animated: any key of the scene
        f.object = -1;
        f.layer = -1;
    }
}

static int autokey_flags(const App* app) {
    return (app->autokey_available || app->autokey_profile_available ? KEYF_AVAILABLE : 0) | (app->autokey_replace ? KEYF_REPLACE : 0) |
           (app->autokey_needed ? KEYF_NEEDED : 0);
}

void app_autokey(App* app, int object_index) {
    Scene* s = &app->scene;
    if (!app->autokey || object_index < 0 || object_index >= s->object_count) return;
    int r = anim_key_object(s, object_index, (float)s->frame_current, KEY_ALL, s->layer_active, autokey_flags(app));
    if (r > 0) app_keying_groups_after_key(app, object_index, "", autokey_flags(app));
    if (r == -1) app_set_status(app, TR("A camada '%s' está travada"), s->layers[s->layer_active].name);
}

void app_autokey_bones(App* app) {
    Scene* s = &app->scene;
    Armature* a = app_pose_armature(app);
    if (!app->autokey || !a) return;
    for (int b = 0; b < a->bone_count; b++)
        if (app_pose_bone_keyed(app, a, b) &&
            anim_key_bone(s, app->edit_object, b, (float)s->frame_current, KEY_ALL, s->layer_active, autokey_flags(app)) > 0)
            app_keying_groups_after_key(app, app->edit_object, a->bones[b].name, autokey_flags(app));
}

void app_delete_selected_keys(App* app) {
    AnimFilter f = app_anim_filter(app);
    int gp = gp_anim_delete_selected(&app->scene, &f); // Grease Pencil keyframes (gpencil_timeline.h)
    int n = anim_keys_delete_selected(&app->scene, &f) + gp;
    if (!n) return;
    app_anim_changed(app);
    undo_push(app, N_("Excluir keyframes"));
    app_set_status(app, TR("%d keyframe(s) excluído(s)"), n);
}

void app_set_selected_keys_interp(App* app, int interp) {
    AnimFilter f = app_anim_filter(app);
    if (!anim_keys_selected_count(&app->scene, &f)) {
        app_set_status(app, TR("Selecione keyframes na linha do tempo"));
        return;
    }
    anim_keys_set_interp_selected(&app->scene, &f, interp);
    app_anim_changed(app);
    undo_push(app, N_("Interpolação"));
}

// ---------------------------------------------------------------------------
// Layers
// ---------------------------------------------------------------------------

void app_layer_add(App* app, int mode) {
    Scene* s = &app->scene;
    int l = anim_layer_add(s, NULL, mode);
    if (l < 0) {
        app_set_status(app, TR("Limite de %d camadas de animação"), TL_MAX_ANIM_LAYERS);
        return;
    }
    anim_layer_add_selected(s, l); // Maya: Create Layer from Selected
    undo_push(app, N_("Nova camada de animação"));
    app_set_status(app, TR("Camada '%s' criada"), s->layers[l].name);
}

void app_layer_remove(App* app, int layer) {
    Scene* s = &app->scene;
    if (layer <= 0 || layer >= s->layer_count) return;
    anim_layer_remove(s, layer);
    app_anim_changed(app);
    undo_push(app, N_("Excluir camada de animação"));
}

void app_layer_merge_down(App* app, int layer) {
    Scene* s = &app->scene;
    if (layer <= 0 || layer >= s->layer_count) return;
    char name[TL_LAYER_NAME_LEN];
    snprintf(name, sizeof name, "%s", s->layers[layer].name);
    if (!anim_layer_merge_down(s, layer)) {
        app_set_status(app, TR("Não foi possível mesclar (a camada de baixo está travada?)"));
        return;
    }
    app_anim_changed(app);
    undo_push(app, N_("Mesclar camadas"));
    app_set_status(app, TR("Camada '%s' mesclada em '%s'"), name, s->layers[layer - 1].name);
}

void app_layer_extract(App* app) {
    Scene* s = &app->scene;
    int posed = app_pose_armature(app) ? app->edit_object : -1;
    int l = anim_layer_extract(s, s->layer_active, posed);
    if (l < 0) {
        app_set_status(app, TR("Nada a extrair: a seleção não tem curvas na camada ativa"));
        return;
    }
    app_anim_changed(app);
    undo_push(app, N_("Extrair para nova camada"));
    app_set_status(app, TR("Animação extraída para '%s'"), s->layers[l].name);
}

void app_layer_members(App* app, int layer, bool add) {
    Scene* s = &app->scene;
    int n = add ? anim_layer_add_selected(s, layer) : anim_layer_remove_selected(s, layer);
    if (!n) return;
    app_anim_changed(app);
    undo_push(app, add ? N_("Adicionar à camada") : N_("Remover da camada"));
}

void app_layer_select_members(App* app, int layer) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) return;
    scene_deselect_all(s);
    for (int i = 0; i < s->object_count; i++)
        if (anim_layer_has_member(s, layer, i)) {
            s->objects[i].selected = true;
            s->active = i;
        }
    undo_push(app, N_("Selecionar membros da camada"));
}

// ---------------------------------------------------------------------------
// Pose tools
// ---------------------------------------------------------------------------

typedef struct PoseClipBone {
    char name[TL_BONE_NAME_LEN];
    vec3 loc, scale;
    float quat[4];
    BBoneCurve bbone; // the B-Bone pose values
} PoseClipBone;

static PoseClipBone* g_pose_clip;
static int g_pose_clip_count;

void app_pose_copy(App* app) {
    Armature* a = app_pose_armature(app);
    if (!a) return;
    int n = armature_selected_count(a);
    if (!n) {
        app_set_status(app, TR("Selecione ossos para copiar a pose"));
        return;
    }
    PoseClipBone* c = realloc(g_pose_clip, sizeof *c * (size_t)n);
    if (!c) return;
    g_pose_clip = c;
    g_pose_clip_count = 0;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        if (!bone->select) continue;
        PoseClipBone* d = &g_pose_clip[g_pose_clip_count++];
        snprintf(d->name, sizeof d->name, "%s", bone->name);
        d->loc = bone->loc;
        d->scale = bone->scale;
        memcpy(d->quat, bone->quat, sizeof d->quat);
        d->bbone = bone->bbone_pose;
    }
    app_set_status(app, TR("Pose copiada (%d osso(s))"), g_pose_clip_count);
}

void app_pose_paste(App* app, bool flipped) {
    Armature* a = app_pose_armature(app);
    if (!a || !g_pose_clip_count) {
        app_set_status(app, TR("Nenhuma pose copiada"));
        return;
    }
    bool any_sel = armature_selected_count(a) > 0;
    int n = 0;
    for (int i = 0; i < g_pose_clip_count; i++) {
        const PoseClipBone* c = &g_pose_clip[i];
        char name[TL_BONE_NAME_LEN];
        if (flipped) bone_mirror_name(c->name, name, sizeof name);
        else snprintf(name, sizeof name, "%s", c->name);
        int b = armature_find_bone(a, name);
        if (b < 0 || (any_sel && !a->bones[b].select)) continue;
        Bone* bone = &a->bones[b];
        bone->loc = c->loc;
        bone->scale = c->scale;
        memcpy(bone->quat, c->quat, sizeof bone->quat);
        bone->bbone_pose = c->bbone;
        if (flipped) {
            anim_mirror_bone_values(&bone->loc, bone->quat);
            bbone_curve_mirror(&bone->bbone_pose);
        }
        n++;
    }
    if (!n) return;
    armature_update(a);
    app_autokey_bones(app);
    scene_update_world(&app->scene);
    undo_push(app, flipped ? N_("Colar pose espelhada") : N_("Colar pose"));
}

int app_pose_library_add(App* app, const char* name) { return app_pose_library_add_ex(app, name, POSE_ROLE_ANIMATION); }

int app_pose_library_add_ex(App* app, const char* name, int role) {
    Scene* s = &app->scene;
    Armature* a = app_pose_armature(app);
    if (!a) {
        app_set_status(app, TR("Entre no Modo Pose para guardar uma pose"));
        return -1;
    }
    int slot = scene_add_action(s, name && name[0] ? name : "Pose");
    if (slot < 0) return -1;
    Action* act = &s->actions[slot];
    act->is_pose = true;
    act->pose_role = role >= 0 && role < POSE_ROLE_COUNT ? role : POSE_ROLE_ANIMATION;
    if (app->edit_object >= 0 && app->edit_object < s->object_count) // its character (the library's Selected Only)
        snprintf(act->pose_owner, sizeof act->pose_owner, "%s", s->objects[app->edit_object].name);
    bool any_sel = armature_selected_count(a) > 0;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        if (any_sel && !bone->select) continue;
        const float v[10] = { bone->loc.x,   bone->loc.y,   bone->loc.z,   bone->quat[1], bone->quat[2],
                              bone->quat[3], bone->scale.x, bone->scale.y, bone->scale.z, bone->quat[0] };
        for (int ch = 0; ch < 10; ch++) {
            FCurve* c = action_ensure_curve(act, bone->name, ch, NULL);
            if (c) fcurve_insert(c, 1.0f, v[ch]);
        }
    }
    undo_push(app, N_("Adicionar pose à biblioteca"));
    app_set_status(app, TR("Pose '%s' guardada"), act->name);
    app_pose_thumb_refresh(app, slot); // its square preview through the camera, in the background (app_animtl.c)
    return slot;
}

void app_pose_library_apply(App* app, int action, float blend, bool flipped) {
    app_pose_library_apply_ex(app, action, blend, flipped, true);
}

void app_pose_library_apply_ex(App* app, int action, float blend, bool flipped, bool only_selected) {
    Scene* s = &app->scene;
    Armature* a = app_pose_armature(app);
    const Action* act = scene_action_c(s, action);
    if (!a || !act) return;
    // animtools.c (the pose library's previews use it too); only_selected: the selected bones, when any is
    if (!at_pose_apply(a, act, blend, flipped, only_selected)) {
        app_set_status(app, "%s", TR("Nenhum osso da pose neste personagem (ou nos ossos selecionados)"));
        return;
    }
    app_autokey_bones(app);
    scene_update_world(s);
    undo_push(app, N_("Aplicar pose da biblioteca"));
}

// --- Breakdowner / push / relax ---------------------------------------------------------------------------------------

typedef struct SliderItem {
    int object, bone;
    float cur[10], prev[10], next[10], interp[10];
    float t;           // where the current frame sits between the keys (0..1)
    bool ok;
} SliderItem;

typedef struct PoseSnapshot {
    SliderItem* items;
    int count;
} PoseSnapshot;

static void read_target(const Scene* s, int object, int bone, float* v) {
    const Object* o = &s->objects[object];
    if (bone < 0) {
        const float x[10] = { o->loc.x, o->loc.y, o->loc.z, o->rot.x, o->rot.y, o->rot.z, o->scale.x, o->scale.y, o->scale.z, 1.0f };
        memcpy(v, x, sizeof x);
        return;
    }
    const Bone* b = &s->armatures[o->armature].bones[bone];
    const float x[10] = { b->loc.x, b->loc.y, b->loc.z, b->quat[1], b->quat[2], b->quat[3], b->scale.x, b->scale.y, b->scale.z, b->quat[0] };
    memcpy(v, x, sizeof x);
}

static void write_target(Scene* s, int object, int bone, const float* v) {
    Object* o = &s->objects[object];
    if (bone < 0) {
        o->loc = v3(v[0], v[1], v[2]);
        o->rot = v3(v[3], v[4], v[5]);
        o->scale = v3(v[6], v[7], v[8]);
        return;
    }
    Bone* b = &s->armatures[o->armature].bones[bone];
    b->loc = v3(v[0], v[1], v[2]);
    b->quat[0] = v[9];
    b->quat[1] = v[3];
    b->quat[2] = v[4];
    b->quat[3] = v[5];
    b->scale = v3(v[6], v[7], v[8]);
}

// a toward b by t; bones blend their rotation as quaternions.
static void mix_values(const float* a, const float* b, float t, bool bone, float* out) {
    for (int k = 0; k < 10; k++) out[k] = a[k] + (b[k] - a[k]) * t;
    if (!bone) return;
    float qa[4] = { a[9], a[3], a[4], a[5] }, qb[4] = { b[9], b[3], b[4], b[5] }, q[4];
    quat_normalize(qa);
    quat_normalize(qb);
    if (t >= 0.0f && t <= 1.0f) {
        quat_slerp(qa, qb, t, q);
    } else { // overshoot: extrapolate along the arc
        float inv[4], d[4], dp[4];
        quat_conjugate(qa, inv);
        quat_mul(inv, qb, d);
        quat_pow(d, t, dp);
        quat_mul(qa, dp, q);
    }
    out[9] = q[0];
    out[3] = q[1];
    out[4] = q[2];
    out[5] = q[3];
}

void app_pose_slider_begin(App* app, int mode) {
    Scene* s = &app->scene;
    if (app->pose_slider || app->view.modal != MODAL_NONE) return;
    Armature* a = app_pose_armature(app);
    int cap = a ? a->bone_count : s->object_count;
    PoseSnapshot* snap = calloc(1, sizeof *snap);
    if (!snap) return;
    snap->items = calloc((size_t)(cap ? cap : 1), sizeof *snap->items);
    if (!snap->items) {
        free(snap);
        return;
    }
    float frame = (float)s->frame_current;
    int usable = 0;
    for (int i = 0; i < cap; i++) {
        int object = a ? app->edit_object : i, bone = a ? i : -1;
        if (a ? (!a->bones[i].select || !armature_bone_visible(a, i)) : !s->objects[i].selected) continue;
        SliderItem* it = &snap->items[snap->count++];
        it->object = object;
        it->bone = bone;
        read_target(s, object, bone, it->cur);
        float fp, fn;
        if (anim_target_neighbor_keys(s, object, bone, frame, &fp, &fn)) {
            memcpy(it->prev, it->cur, sizeof it->prev);
            memcpy(it->next, it->cur, sizeof it->next);
            anim_target_values(s, object, bone, fp, it->prev);
            anim_target_values(s, object, bone, fn, it->next);
            it->t = fn > fp ? (frame - fp) / (fn - fp) : 0.5f;
            mix_values(it->prev, it->next, it->t, bone >= 0, it->interp);
            it->ok = true;
            usable++;
        }
    }
    if (!usable) {
        free(snap->items);
        free(snap);
        app_set_status(app, TR("Precisa de keyframes antes e depois do quadro atual"));
        return;
    }
    app->pose_slider = mode;
    app->pose_slider_saved = snap;
    app->pose_slider_x0 = igGetIO_Nil()->MousePos.x;
    app->pose_slider_factor = mode == POSE_SLIDER_BREAKDOWN ? 0.5f : 0.0f;
    app_pose_slider_update(app, app->pose_slider_x0);
}

void app_pose_slider_update(App* app, float mx) {
    if (!app->pose_slider || !app->pose_slider_saved) return;
    float f = (mx - app->pose_slider_x0) / (300.0f * app->ui_scale);
    if (app->pose_slider == POSE_SLIDER_BREAKDOWN) f += 0.5f;
    if (igGetIO_Nil()->KeyCtrl) f = roundf(f * 10.0f) / 10.0f; // steps of 10%, as Blender's snapping
    app_pose_slider_set(app, f);
}

void app_pose_slider_set(App* app, float f) {
    PoseSnapshot* snap = app->pose_slider_saved;
    if (!app->pose_slider || !snap) return;
    Scene* s = &app->scene;
    app->pose_slider_factor = f;
    for (int i = 0; i < snap->count; i++) {
        SliderItem* it = &snap->items[i];
        float v[10];
        if (!it->ok) continue;
        bool bone = it->bone >= 0;
        if (app->pose_slider == POSE_SLIDER_BREAKDOWN) mix_values(it->prev, it->next, f, bone, v);
        else if (app->pose_slider == POSE_SLIDER_PUSH) mix_values(it->interp, it->cur, 1.0f + f, bone, v);
        else mix_values(it->cur, it->interp, clampf(f, 0.0f, 1.0f), bone, v);
        write_target(s, it->object, it->bone, v);
    }
    scene_update_world(s);
}

void app_pose_slider_end(App* app, bool confirm) {
    PoseSnapshot* snap = app->pose_slider_saved;
    int mode = app->pose_slider;
    if (!mode || !snap) return;
    Scene* s = &app->scene;
    app->pose_slider = POSE_SLIDER_NONE;
    if (!confirm) {
        for (int i = 0; i < snap->count; i++) write_target(s, snap->items[i].object, snap->items[i].bone, snap->items[i].cur);
    } else if (app->autokey) {
        for (int i = 0; i < snap->count; i++) {
            if (!snap->items[i].ok) continue;
            if (snap->items[i].bone >= 0)
                anim_key_bone(s, snap->items[i].object, snap->items[i].bone, (float)s->frame_current, KEY_ALL, s->layer_active, 0);
            else
                anim_key_object(s, snap->items[i].object, (float)s->frame_current, KEY_ALL, s->layer_active, 0);
        }
    }
    free(snap->items);
    free(snap);
    app->pose_slider_saved = NULL;
    scene_update_world(s);
    if (confirm)
        undo_push(app, mode == POSE_SLIDER_BREAKDOWN ? N_("Breakdown") : mode == POSE_SLIDER_PUSH ? N_("Empurrar pose")
                                                                                                    : N_("Relaxar pose"));
}

void app_select_mirror(App* app, bool extend) {
    Armature* a = app_pose_armature(app);
    if (!a) a = app_edit_armature(app);
    if (!a) return;
    int n = a->bone_count;
    bool* want = calloc((size_t)(n ? n : 1), sizeof *want);
    if (!want) return;
    for (int b = 0; b < n; b++) {
        if (!a->bones[b].select) continue;
        int m = armature_mirror_bone(a, b);
        if (m >= 0) want[m] = true;
        if (extend) want[b] = true;
    }
    int active_m = a->active >= 0 ? armature_mirror_bone(a, a->active) : -1;
    for (int b = 0; b < n; b++) a->bones[b].select = want[b];
    if (active_m >= 0) a->active = active_m;
    free(want);
    undo_push(app, N_("Selecionar espelho"));
}

void app_apply_visual(App* app) {
    Armature* a = app_pose_armature(app);
    if (!a) return;
    armature_update(a);
    armature_apply_visual(a, armature_selected_count(a) > 0);
    armature_update(a);
    app_autokey_bones(app);
    scene_update_world(&app->scene);
    undo_push(app, N_("Aplicar transformação visual"));
}

// The IK constraint that involves bone b (b is its effector, in its chain or its target): effector and index.
static bool find_ik(const Armature* a, int b, int* eff, int* con) {
    for (int e = 0; e < a->bone_count; e++) {
        const Bone* bone = &a->bones[e];
        for (int c = 0; c < bone->con_count; c++) {
            const BoneConstraint* k = &bone->cons[c];
            if (k->type != CON_IK) continue;
            bool hit = e == b || armature_find_bone(a, k->target) == b || armature_find_bone(a, k->pole) == b;
            int depth = 0;
            for (int j = bone->parent; j >= 0 && !hit && (k->chain <= 0 || ++depth < k->chain); j = a->bones[j].parent)
                hit = j == b;
            if (hit) {
                *eff = e;
                *con = c;
                return true;
            }
        }
    }
    return false;
}

void app_ikfk_switch(App* app, bool to_fk) {
    Scene* s = &app->scene;
    Armature* a = app_pose_armature(app);
    if (!a || a->active < 0) return;
    int eff, ci;
    if (!find_ik(a, a->active, &eff, &ci)) {
        app_set_status(app, TR("O osso ativo não faz parte de uma IK"));
        return;
    }
    BoneConstraint* c = &a->bones[eff].cons[ci];
    char prop[16];
    snprintf(prop, sizeof prop, "con%d", ci);
    armature_update(a);
    // The chain's bones (the effector and its parents up the chain).
    int chain[64], n = 0;
    for (int j = eff; j >= 0 && n < 64 && (c->chain <= 0 || n < c->chain); j = a->bones[j].parent) chain[n++] = j;
    if (to_fk) {
        // Snap FK to IK: the chain keeps its solved pose in its channels, then the IK turns off.
        for (int k = 0; k < a->bone_count; k++) a->bones[k].select = false;
        for (int k = 0; k < n; k++) a->bones[chain[k]].select = true;
        armature_apply_visual(a, true);
        c->influence = 0.0f;
    } else {
        // Snap IK to FK: the target goes to the chain's tip, then the IK turns on.
        int t = armature_find_bone(a, c->target);
        if (t >= 0) {
            vec3 tip = c->use_tail ? bone_pose_tail(&a->bones[eff]) : bone_pose_head(&a->bones[eff]);
            mat4 m = a->bones[t].pose;
            m.m[12] = tip.x;
            m.m[13] = tip.y;
            m.m[14] = tip.z;
            armature_set_pose_matrix(a, t, m);
            chain[n++] = t;
        }
        c->influence = 1.0f;
    }
    armature_update(a);
    if (app->autokey) {
        float frame = (float)s->frame_current;
        for (int k = 0; k < n; k++) anim_key_bone(s, app->edit_object, chain[k], frame, KEY_ALL, s->layer_active, 0);
        anim_key_prop(s, app->edit_object, a->bones[eff].name, prop, c->influence, frame, s->layer_active);
    }
    scene_update_world(s);
    undo_push(app, to_fk ? N_("IK para FK") : N_("FK para IK"));
    app_set_status(app, to_fk ? TR("Cadeia em FK (IK desligada, pose mantida)") : TR("Cadeia em IK (alvo na ponta)"));
}

void app_bones_hide(App* app, bool hide, bool unselected) {
    Armature* a = app_pose_armature(app);
    if (!a) a = app_edit_armature(app);
    if (!a) return;
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bone = &a->bones[b];
        if (!hide) {
            if (bone->hide) {
                bone->hide = false;
                bone->select = true; // Blender selects what it reveals
                n++;
            }
        } else if (!bone->hide && bone->select != unselected) {
            bone->hide = true;
            bone->select = false;
            n++;
        }
    }
    if (!n) return;
    if (a->active >= 0 && a->bones[a->active].hide) a->active = -1;
    undo_push(app, hide ? N_("Ocultar ossos") : N_("Reexibir ossos"));
}

void app_bake(App* app, int start, int end, int step, bool selected_bones, bool clear_constraints) {
    Scene* s = &app->scene;
    int object = app_pose_armature(app) ? app->edit_object : s->active;
    if (object < 0 || object >= s->object_count) {
        app_set_status(app, TR("Selecione um objeto para assar a animação"));
        return;
    }
    double t0 = tl_time_seconds();
    int frames = anim_bake(s, object, start, end, step, s->layer_active, selected_bones, clear_constraints);
    if (!frames) {
        app_set_status(app, TR("Nada assado (camada travada?)"));
        return;
    }
    if (app->ag_live_object == object) app->ag_live_object = -1;
    undo_push(app, N_("Assar animação"));
    app_set_status(app, TR("Animação assada: %d quadros em %.2f s"), frames, tl_time_seconds() - t0);
}

// ---------------------------------------------------------------------------
// Markers
// ---------------------------------------------------------------------------

void app_marker_add(App* app) {
    Scene* s = &app->scene;
    if (s->marker_count == s->marker_cap) {
        int cap = s->marker_cap ? s->marker_cap * 2 : 16;
        TimeMarker* m = realloc(s->markers, sizeof *m * (size_t)cap);
        if (!m) return;
        s->markers = m;
        s->marker_cap = cap;
    }
    for (int i = 0; i < s->marker_count; i++) s->markers[i].select = false;
    TimeMarker* m = &s->markers[s->marker_count++];
    memset(m, 0, sizeof *m);
    m->frame = s->frame_current;
    snprintf(m->name, sizeof m->name, "F_%02d", s->frame_current); // Blender's default marker name
    m->select = true;
    undo_push(app, N_("Adicionar marcador"));
}

void app_marker_remove_selected(App* app) {
    Scene* s = &app->scene;
    if (s->lock_markers) return; // Blender's Lock Markers
    int w = 0;
    for (int i = 0; i < s->marker_count; i++)
        if (!s->markers[i].select) s->markers[w++] = s->markers[i];
    if (w == s->marker_count) return;
    s->marker_count = w;
    undo_push(app, N_("Excluir marcadores"));
}

int app_marker_camera_pick(const App* app) {
    const Scene* s = &app->scene;
    if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_CAMERA) return s->active;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_CAMERA && s->objects[i].selected) return i;
    return render_find_camera(s);
}

int app_marker_camera_bind(App* app) {
    Scene* s = &app->scene;
    int cam = app_marker_camera_pick(app);
    if (cam < 0) {
        app_set_status(app, "%s", TR("Selecione uma câmera para ligar ao marcador deste quadro"));
        return -1;
    }
    int m = marker_camera_bind(s, s->frame_current, cam);
    if (m < 0) return -1;
    undo_push(app, N_("Ligar câmera aos marcadores"));
    app_set_status(app, TR("Câmera %s ligada ao marcador do quadro %d"), s->objects[cam].name, s->frame_current);
    return m;
}

int app_marker_camera_unbind(App* app) {
    int n = markers_camera_unbind_selected(&app->scene);
    if (n) undo_push(app, N_("Desligar câmera dos marcadores"));
    app_set_status(app, TR("%d marcador(es) sem câmera"), n);
    return n;
}

// ---------------------------------------------------------------------------
// AnimGraph
// ---------------------------------------------------------------------------

int app_graph_new(App* app) {
    Scene* s = &app->scene;
    int g = scene_add_graph(s, "AnimGraph");
    if (g < 0) return -1;
    app->ag_editor_graph = g;
    if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_ARMATURE) {
        s->objects[s->active].anim_graph = g;
        s->objects[s->active].anim_graph_on = true;
    }
    undo_push(app, N_("Novo AnimGraph"));
    return g;
}

void app_graph_live(App* app, bool live) {
    Scene* s = &app->scene;
    if (app->ag_live_object >= 0 && app->ag_live_object < s->object_count) animgraph_set_live(s, app->ag_live_object, false);
    app->ag_live_object = -1;
    if (live) {
        int o = s->active;
        if (o < 0 || o >= s->object_count || !scene_graph(s, s->objects[o].anim_graph)) {
            app_set_status(app, TR("O objeto ativo não tem AnimGraph"));
            return;
        }
        s->objects[o].anim_graph_on = true;
        animgraph_set_live(s, o, true);
        app->ag_live_object = o;
    }
    app_anim_changed(app);
}

// ---------------------------------------------------------------------------
// Motion paths
// ---------------------------------------------------------------------------

typedef struct MotionPaths {
    MotionPath* paths;
    int count, cap;
    unsigned serial;
    int frame_key, f0, f1;
    uint64_t sel_hash;
    bool valid;
} MotionPaths;

static uint64_t selection_hash(App* app) {
    Scene* s = &app->scene;
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < s->object_count; i++) h = (h ^ (uint64_t)(s->objects[i].selected ? i + 1 : 0)) * 1099511628211ull;
    Armature* a = app_pose_armature(app);
    if (a)
        for (int b = 0; b < a->bone_count; b++) h = (h ^ (uint64_t)(a->bones[b].select ? b + 7 : 0)) * 1099511628211ull;
    h ^= (uint64_t)(app->mode * 31 + app->edit_object);
    return h;
}

static void paths_free(MotionPaths* mp) {
    for (int i = 0; i < mp->count; i++) {
        free(mp->paths[i].pts);
        free(mp->paths[i].keyed);
    }
    mp->count = 0;
}

// Saves every transform the evaluation may overwrite, so unkeyed edits survive computing the paths.
typedef struct StateSave {
    float* obj;  // 9 per object
    float* bone; // 10 per bone of each armature, in slot order
    int bones;
} StateSave;

static bool state_save(const Scene* s, StateSave* st) {
    st->bones = 0;
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) st->bones += s->armatures[i].bone_count;
    st->obj = malloc(sizeof *st->obj * 9 * (size_t)(s->object_count ? s->object_count : 1));
    st->bone = malloc(sizeof *st->bone * 10 * (size_t)(st->bones ? st->bones : 1));
    if (!st->obj || !st->bone) {
        free(st->obj);
        free(st->bone);
        return false;
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        float* v = &st->obj[i * 9];
        v[0] = o->loc.x, v[1] = o->loc.y, v[2] = o->loc.z, v[3] = o->rot.x, v[4] = o->rot.y, v[5] = o->rot.z;
        v[6] = o->scale.x, v[7] = o->scale.y, v[8] = o->scale.z;
    }
    int k = 0;
    for (int i = 0; i < s->armature_cap; i++) {
        if (!s->armatures[i].used) continue;
        for (int b = 0; b < s->armatures[i].bone_count; b++, k++) {
            const Bone* bone = &s->armatures[i].bones[b];
            float* v = &st->bone[k * 10];
            v[0] = bone->loc.x, v[1] = bone->loc.y, v[2] = bone->loc.z, v[3] = bone->scale.x, v[4] = bone->scale.y;
            v[5] = bone->scale.z;
            memcpy(&v[6], bone->quat, sizeof bone->quat);
        }
    }
    return true;
}

static void state_restore(Scene* s, StateSave* st) {
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        const float* v = &st->obj[i * 9];
        o->loc = v3(v[0], v[1], v[2]);
        o->rot = v3(v[3], v[4], v[5]);
        o->scale = v3(v[6], v[7], v[8]);
    }
    int k = 0;
    for (int i = 0; i < s->armature_cap; i++) {
        if (!s->armatures[i].used) continue;
        for (int b = 0; b < s->armatures[i].bone_count; b++, k++) {
            Bone* bone = &s->armatures[i].bones[b];
            const float* v = &st->bone[k * 10];
            bone->loc = v3(v[0], v[1], v[2]);
            bone->scale = v3(v[3], v[4], v[5]);
            memcpy(bone->quat, &v[6], sizeof bone->quat);
        }
    }
    free(st->obj);
    free(st->bone);
    scene_update_world(s);
}

static bool target_keyed(const Scene* s, int object, const char* bone, float frame) {
    for (int l = 0; l < s->layer_count; l++)
        if (anim_target_channels(s, object, l, bone, frame, true)) return true;
    return false;
}

void app_motion_paths_invalidate(App* app) {
    if (app->paths) app->paths->valid = false;
}

const MotionPath* app_motion_paths(App* app, int* count) {
    *count = 0;
    if (!app->paths_on) return NULL;
    if (!app->paths) {
        app->paths = calloc(1, sizeof *app->paths);
        if (!app->paths) return NULL;
    }
    MotionPaths* mp = app->paths;
    Scene* s = &app->scene;
    int f0, f1;
    if (app->paths_before > 0 || app->paths_after > 0) {
        f0 = s->frame_current - app->paths_before;
        f1 = s->frame_current + app->paths_after;
    } else {
        f0 = s->frame_start;
        f1 = s->frame_end;
    }
    if (f1 - f0 > 2000) f1 = f0 + 2000;
    uint64_t sel = selection_hash(app);
    bool around = app->paths_before > 0 || app->paths_after > 0;
    int fkey = around ? s->frame_current : 0;
    if (mp->valid && mp->serial == app->edit_serial && mp->f0 == f0 && mp->f1 == f1 && mp->sel_hash == sel &&
        mp->frame_key == fkey && !app->playing && app->view.modal == MODAL_NONE) {
        *count = mp->count;
        return mp->paths;
    }
    if (mp->valid && (app->playing || app->view.modal != MODAL_NONE)) { // keep the old ones while things move
        *count = mp->count;
        return mp->paths;
    }
    paths_free(mp);
    mp->valid = true;
    mp->serial = app->edit_serial;
    mp->f0 = f0;
    mp->f1 = f1;
    mp->sel_hash = sel;
    mp->frame_key = fkey;
    // Targets: the selected bones in Pose Mode, else the selected objects.
    Armature* pa = app_pose_armature(app);
    int nt = pa ? pa->bone_count : s->object_count;
    for (int i = 0; i < nt; i++) {
        bool take = pa ? pa->bones[i].select && armature_bone_visible(pa, i) : s->objects[i].selected;
        if (!take) continue;
        if (mp->count == mp->cap) {
            int cap = mp->cap ? mp->cap * 2 : 8;
            MotionPath* np = realloc(mp->paths, sizeof *np * (size_t)cap);
            if (!np) break;
            mp->paths = np;
            mp->cap = cap;
        }
        MotionPath* p = &mp->paths[mp->count];
        p->object = pa ? app->edit_object : i;
        p->bone = pa ? i : -1;
        p->first = f0;
        p->count = f1 - f0 + 1;
        p->pts = calloc((size_t)p->count, sizeof *p->pts);
        p->keyed = calloc((size_t)p->count, 1);
        if (!p->pts || !p->keyed) {
            free(p->pts);
            free(p->keyed);
            break;
        }
        mp->count++;
    }
    if (!mp->count) return NULL;
    StateSave st;
    if (!state_save(s, &st)) return NULL;
    for (int f = f0; f <= f1; f++) {
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
        for (int i = 0; i < mp->count; i++) {
            MotionPath* p = &mp->paths[i];
            const Object* o = &s->objects[p->object];
            if (p->bone < 0) {
                p->pts[f - f0] = object_world_pos(o);
                p->keyed[f - f0] = target_keyed(s, p->object, "", (float)f);
            } else {
                const Armature* a = &s->armatures[o->armature];
                p->pts[f - f0] = mat4_mul_point(object_matrix(o), bone_pose_tail(&a->bones[p->bone]));
                p->keyed[f - f0] = target_keyed(s, p->object, a->bones[p->bone].name, (float)f);
            }
        }
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    state_restore(s, &st);
    *count = mp->count;
    return mp->paths;
}
