// X-axis symmetry operators of the app (armature_mirror.h / anim_mirror.h behind them): the header's X mirror toggle,
// the mirror applied inside G / R / S (Edit and Pose Mode, Relative), Symmetrize, Auto-Name, Flip Names, Extrude
// Forked and Mirror Animation.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "pose_limits.h"
#include "armature_mirror.h"

// The transform in progress: Pose Mode's Relative offsets (per bone, channel space) and Extrude Forked, which mirrors
// its two new bones even with the X mirror off.
static mat4* s_offset;
static uint8_t* s_has_offset;
static int s_offset_cap;
static bool s_force, s_force_next;

static Armature* mode_armature(App* app) {
    if (app->mode != MODE_EDIT && app->mode != MODE_POSE) return NULL;
    return object_armature(&app->scene, app_mode_object(app));
}

bool app_mirror_active(App* app) {
    Armature* a = mode_armature(app);
    if (!a) return false;
    return app->mode == MODE_EDIT ? a->use_mirror_x : a->pose_mirror_x;
}

void app_mirror_toggle(App* app) {
    Armature* a = mode_armature(app);
    if (!a) return;
    bool* v = app->mode == MODE_EDIT ? &a->use_mirror_x : &a->pose_mirror_x;
    *v = !*v;
    app_set_status(app, *v ? TR("Espelho X ligado") : TR("Espelho X desligado"));
    undo_push(app, N_("Espelho X"));
}

// Pose Mode moves the selected bones without a selected ancestor (app.c's pose_bone_moves).
static bool pose_moves(const Armature* a, int b) {
    const Bone* bone = &a->bones[b];
    if (!bone->select || !armature_bone_visible(a, b)) return false;
    for (int p = bone->parent, guard = 0; p >= 0 && p < a->bone_count && guard <= a->bone_count;
         p = a->bones[p].parent, guard++)
        if (a->bones[p].select && armature_bone_visible(a, p)) return false;
    return true;
}

// Of a pair where both bones move, the one that drives the other: the active bone, else the lower index.
static bool leads(const Armature* a, int b, int m) { return b == a->active || (m != a->active && b < m); }

static mat4 chan(vec3 loc, const float q[4], vec3 scale) {
    float n[4] = { q[0], q[1], q[2], q[3] };
    quat_normalize(n);
    return mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(n), mat4_scale(scale)));
}

void app_mirror_transform_begin(App* app) {
    s_force = s_force_next;
    s_force_next = false;
    Armature* a = mode_armature(app);
    if (!a || app->mode != MODE_POSE || !a->pose_mirror_x) return;
    if (a->bone_count > s_offset_cap) {
        int cap = a->bone_count * 2;
        mat4* o = realloc(s_offset, sizeof *o * (size_t)cap);
        if (o) s_offset = o;
        uint8_t* h = realloc(s_has_offset, (size_t)cap);
        if (h) s_has_offset = h;
        if (!o || !h) return;
        s_offset_cap = cap;
    }
    memset(s_has_offset, 0, (size_t)a->bone_count);
    if (!a->pose_mirror_relative) return;
    // Blender's pose_mirror_info_init: offset = mirror's channel * (flipped channel of the moved bone)^-1.
    const ArmMirrorMap* map = armature_mirror_map(a);
    for (int b = 0; b < a->bone_count && b < map->count; b++) {
        int m = map->pair[b];
        if (m < 0 || m == b || !pose_moves(a, b) || (pose_moves(a, m) && !leads(a, b, m))) continue;
        const Bone* src = &a->bones[b];
        vec3 loc = src->loc, sc = src->scale;
        float q[4];
        memcpy(q, src->quat, sizeof q);
        arm_mirror_channel(map, b, &loc, q, &sc, a->bones[m].quat);
        mat4 inv;
        if (!mat4_inverse(chan(loc, q, sc), &inv)) continue;
        const Bone* dst = &a->bones[m];
        s_offset[m] = mat4_mul(chan(dst->loc, dst->quat, dst->scale), inv);
        s_has_offset[m] = 1;
    }
}

// Pose Mode: the mirrors of the moved bones take their mirrored channels (Blender's pose_transform_mirror_update).
static void mirror_pose(Armature* a) {
    const ArmMirrorMap* map = armature_mirror_map(a);
    bool any = false;
    for (int b = 0; b < a->bone_count && b < map->count; b++) {
        int m = map->pair[b];
        if (m < 0 || m == b || !pose_moves(a, b) || (pose_moves(a, m) && !leads(a, b, m))) continue;
        const Bone* src = &a->bones[b];
        Bone* dst = &a->bones[m];
        vec3 loc = src->loc, sc = src->scale;
        float q[4];
        memcpy(q, src->quat, sizeof q);
        arm_mirror_channel(map, b, &loc, q, &sc, dst->quat);
        if (m < s_offset_cap && s_has_offset && s_has_offset[m]) {
            mat4 r;
            mat4_decompose(mat4_mul(s_offset[m], chan(loc, q, sc)), &loc, &r, &sc);
            float hint[4];
            memcpy(hint, dst->quat, sizeof hint);
            quat_from_mat4(r, q);
            if (q[0] * hint[0] + q[1] * hint[1] + q[2] * hint[2] + q[3] * hint[3] < 0.0f)
                for (int k = 0; k < 4; k++) q[k] = -q[k];
        }
        dst->loc = loc;
        memcpy(dst->quat, q, sizeof q);
        dst->scale = sc;
        pose_limit_transform(a, m); // its own Affect Transform limits (the pair may be limited apart)
        if (src->bbone_segments > 1 || dst->bbone_segments > 1) { // the B-Bone shape too, mirrored
            dst->bbone_pose = src->bbone_pose;
            bbone_curve_mirror(&dst->bbone_pose);
        }
        any = true;
    }
    if (any) armature_update(a);
}

void app_mirror_transform_apply(App* app) {
    Armature* a = mode_armature(app);
    if (!a) return;
    if (app->mode == MODE_POSE) {
        if (a->pose_mirror_x) mirror_pose(a);
        return;
    }
    if ((a->use_mirror_x || s_force) && app->xform.joint && a->bone_count <= app->xform.bone_cap) {
        armature_edit_mirror_update(a, app->xform.joint, a->active);
        armature_update(a);
    }
}

bool app_pose_bone_keyed(App* app, const Armature* a, int b) {
    if (a->bones[b].select && armature_bone_visible(a, b)) return true;
    if (!a->pose_mirror_x || app->mode != MODE_POSE) return false;
    const ArmMirrorMap* map = armature_mirror_map(a);
    int m = b < map->count ? map->pair[b] : -1;
    return m >= 0 && m != b && a->bones[m].select && armature_bone_visible(a, m);
}

void app_pose_clear_mirrored(App* app, Armature* a, int channels) {
    if (!a->pose_mirror_x) return;
    const ArmMirrorMap* map = armature_mirror_map(a);
    for (int b = 0; b < a->bone_count && b < map->count; b++) {
        int m = map->pair[b];
        if (m < 0 || m == b || !a->bones[b].select || a->bones[m].select) continue;
        Bone* d = &a->bones[m]; // Blender's pchan_clear_*_with_mirrored
        if (channels & KEY_LOC) d->loc = v3(0, 0, 0);
        if (channels & KEY_ROT) quat_identity(d->quat);
        if (channels & KEY_SCALE) d->scale = v3(1, 1, 1);
    }
    armature_update(a);
}

// ---------------------------------------------------------------------------
// Edit Mode operators
// ---------------------------------------------------------------------------

void app_extrude_forked(App* app) {
    Armature* a = app_edit_armature(app);
    if (!a || app->view.modal != MODAL_NONE) return;
    if (!armature_extrude_mirrored(a, true)) {
        app_set_status(app, TR("Selecione pontas de ossos para extrudar"));
        return;
    }
    armature_update(a);
    s_force_next = true; // the "_R" bones follow the "_L" ones during the move
    app_transform_begin(app, MODAL_GRAB, N_("Extrudar espelhado"));
    app->xform_push_on_cancel = true;
}

void app_symmetrize(App* app) {
    Armature* a = app_edit_armature(app);
    if (!a) return;
    int n = armature_symmetrize_ex(&app->scene, a, -1);
    if (!n) {
        app_set_status(app, TR("Selecione ossos com lado no nome (.L / .R) para simetrizar"));
        return;
    }
    app_evaluate(app);
    app_set_status(app, TR("Simetrizar: %d osso(s) criado(s) ou atualizado(s)"), n);
    undo_push(app, N_("Simetrizar"));
}

static Armature* names_armature(App* app) {
    Armature* a = app_edit_armature(app);
    return a ? a : app_pose_armature(app);
}

void app_bones_autoname(App* app) {
    Armature* a = names_armature(app);
    if (!a) return;
    int n = scene_bones_autoname(&app->scene, a);
    app_set_status(app, TR("Nomes automáticos: %d osso(s) renomeado(s)"), n);
    if (n) {
        app_evaluate(app);
        undo_push(app, N_("Nomes automáticos Esquerda/Direita"));
    }
}

void app_bones_flip_names(App* app) {
    Armature* a = names_armature(app);
    if (!a) return;
    int n = scene_bones_flip_names(&app->scene, a);
    app_set_status(app, TR("Inverter nomes: %d osso(s) renomeado(s)"), n);
    if (n) {
        app_evaluate(app);
        undo_push(app, N_("Inverter nomes"));
    }
}

// ---------------------------------------------------------------------------
// Mirror Animation
// ---------------------------------------------------------------------------

int app_mirror_anim_object(App* app) {
    const Scene* s = &app->scene;
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    return obj >= 0 && obj < s->object_count ? obj : -1;
}

void app_mirror_animation(App* app, int action, const MirrorActionOptions* opt, bool new_action) {
    Scene* s = &app->scene;
    int obj = app_mirror_anim_object(app), layer = s->layer_active;
    bool assigned = obj >= 0 && s->objects[obj].layer_action[layer] == action;
    if (action < 0 && obj >= 0) {
        action = s->objects[obj].layer_action[layer];
        assigned = true;
    }
    if (!scene_action(s, action)) {
        app_set_status(app, TR("Nenhuma action na camada ativa para espelhar"));
        return;
    }
    Armature* arm = obj >= 0 ? anim_object_armature(s, obj) : NULL;
    int target = action;
    if (new_action) {
        target = scene_copy_action(s, action);
        if (target < 0) return;
        char name[TL_ACTION_NAME_LEN];
        snprintf(name, sizeof name, "%.40s.%s", scene_action(s, action)->name, TR("espelhado"));
        scene_rename_action(s, target, name);
        if (assigned) s->objects[obj].layer_action[layer] = target;
    }
    MirrorActionReport rep;
    MirrorActionOptions o = *opt;
    if (!arm) o.selected_only = false;
    anim_mirror_action(scene_action(s, target), arm, &o, &rep);
    app_anim_changed(app);
    undo_push(app, N_("Espelhar animação"));
    char extra[128] = "";
    if (rep.sampled_bones)
        snprintf(extra, sizeof extra, TR("; %d osso(s) sem repouso simétrico reamostrado(s)"), rep.sampled_bones);
    if (rep.open_curves) {
        size_t l = strlen(extra);
        snprintf(extra + l, sizeof extra - l, TR("; %d curva(s) não fecham o ciclo"), rep.open_curves);
    }
    app_set_status(app, TR("Animação espelhada em '%s': %d curva(s)%s"), scene_action(s, target)->name, rep.curves, extra);
}
