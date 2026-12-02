// Locks in time and Reach in the interface (plan item AM29, pose_lock.h): a section of the Pose by dragging tab.
// - Lock: a hand or a foot held where it is at the start frame over a range of frames.
// - Reach: the pose a hand or a foot has now at the current frame (moved by a drag, not keyed yet) spread to the
//   frames around it with a smooth falloff.
// Both write plain keys on an additive layer named "Travas" with its weight (made when missing; the active layer
// stays), so the animation below stays as it is and the weight blends the correction in. One undo step each.
//
// One of the optional pose tools (rule 15.0 of the plan): drawn only inside the Pose by dragging tab.
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "pose_drag.h"
#include "pose_lock.h"
#include "ui.h"

static struct {
    int role_index; // 0 left foot, 1 right foot, 2 left hand, 3 right hand
    int start, end, ease, radius;
    bool rotation;
    bool range_set;
    PoseLockReport last;
    bool has_last;
} g_pt = { .ease = 3, .radius = 6, .rotation = true };

static const int PT_ROLES[4] = { CR_FOOT_L, CR_FOOT_R, CR_HAND_L, CR_HAND_R };

static int lock_layer(Scene* s) {
    const char* name = TR("Travas");
    for (int l = 1; l < s->layer_count; l++)
        if (strcmp(s->layers[l].name, name) == 0 && s->layers[l].mode == LAYER_ADDITIVE && !s->layers[l].lock) return l;
    int active = s->layer_active;
    int l = anim_layer_add(s, name, LAYER_ADDITIVE);
    s->layer_active = active;
    return l;
}

static Armature* posed_armature(App* app, int object) {
    Scene* s = &app->scene;
    if (!posemotion_enabled() || object < 0 || object >= s->object_count) return NULL;
    Armature* a = object_armature(s, &s->objects[object]);
    return a && a->charmap && charmap_bone(a, a->charmap, CR_HIPS) >= 0 ? a : NULL;
}

const PoseLockReport* ui_posetime_last(void) { return g_pt.has_last ? &g_pt.last : NULL; }

// A lock of `role` over [start, end], blended in and out over `ease` frames. Returns the frames keyed (0: nothing).
int ui_posetime_lock(App* app, int object, int role, int start, int end, int ease, bool rotation) {
    Scene* s = &app->scene;
    if (!posed_armature(app, object) || end < start) return 0;
    int layers = s->layer_count, layer = lock_layer(s);
    if (layer < 0) {
        app_set_status(app, "%s", TR("Travas: não há mais camadas de animação livres"));
        return 0;
    }
    PoseLockSpec k;
    memset(&k, 0, sizeof k);
    k.role = role, k.frame_start = start, k.frame_end = end, k.ease_in = ease, k.ease_out = ease, k.rotation = rotation;
    PoseLockReport rep;
    int frames = poselock_bake(s, object, &k, 1, layer, &rep);
    if (!frames) {
        if (s->layer_count > layers) anim_layer_remove(s, layer);
        app_set_status(app, "%s", TR("Travas: nada foi feito"));
        return 0;
    }
    g_pt.last = rep, g_pt.has_last = true;
    app_evaluate(app);
    undo_push(app, N_("Travar no tempo"));
    char label[64];
    charrole_label(role, label, sizeof label);
    app_set_status(app, TR("%s travado nos quadros %d a %d (camada %s): desliza %.2f cm/s"), label, start, end, s->layers[layer].name, rep.slide_after * 100.0f);
    return frames;
}

// A Reach: the role's joint is where it is now at the current frame (the pose on screen, keyed or not) and the frames
// `radius` around take the move with a smooth falloff. Returns the frames keyed (0: the joint is where the animation
// has it already, or nothing to do).
int ui_posetime_reach(App* app, int object, int role, int radius) {
    Scene* s = &app->scene;
    Armature* a = posed_armature(app, object);
    int b = a ? charmap_bone(a, a->charmap, role) : -1;
    if (b < 0) return 0;
    int frame = s->frame_current;
    armature_update(a);
    vec3 now = bone_pose_head(&a->bones[b]);
    // where the animation has it at this frame: the pose on screen is set aside meanwhile and put back
    PoseSnap snap;
    memset(&snap, 0, sizeof snap);
    if (!posesnap_take(&snap, a)) return 0;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    vec3 anim = bone_pose_head(&a->bones[b]);
    posesnap_restore(&snap, a);
    posesnap_free(&snap);
    scene_update_world(s);
    vec3 offset = v3_sub(now, anim);
    if (v3_len(offset) < 1e-5f) {
        app_set_status(app, "%s", TR("Alcance: mova a mão ou o pé neste quadro antes (arrastando a alça)"));
        return 0;
    }
    int layers = s->layer_count, layer = lock_layer(s);
    if (layer < 0) return 0;
    PoseLockSpec k;
    memset(&k, 0, sizeof k);
    k.role = role, k.frame_start = frame, k.frame_end = frame, k.ease_in = radius, k.ease_out = radius;
    k.reach = true, k.offset = offset;
    PoseLockReport rep;
    int frames = poselock_bake(s, object, &k, 1, layer, &rep);
    if (!frames) {
        if (s->layer_count > layers) anim_layer_remove(s, layer);
        return 0;
    }
    g_pt.last = rep, g_pt.has_last = true;
    app_evaluate(app);
    undo_push(app, N_("Alcance"));
    app_set_status(app, TR("Alcance: %.1f cm espalhados em %d quadros (camada %s)"), v3_len(offset) * 100.0f, frames, s->layers[layer].name);
    return frames;
}

static int s_draws;
int ui_posetime_draw_count(void) { return s_draws; }

void ui_posetime_section(App* app, int object) {
    Scene* s = &app->scene;
    if (!posed_armature(app, object)) return;
    s_draws++;
    if (!g_pt.range_set) {
        g_pt.start = s->frame_current, g_pt.end = s->frame_current + 10;
        g_pt.range_set = true;
    }
    igSeparatorText(TR("Travas no tempo"));
    static const char* const names[4] = { N_("Pé esquerdo"), N_("Pé direito"), N_("Mão esquerda"), N_("Mão direita") };
    const char* items[4];
    for (int i = 0; i < 4; i++) items[i] = TR(names[i]);
    ui_prop_combo(TR("Prender"), &g_pt.role_index, items, 4);
    ui_prop_int(TR("Início"), &g_pt.start, 1.0f, -100000, 100000, "%d");
    ui_prop_int(TR("Fim"), &g_pt.end, 1.0f, -100000, 100000, "%d");
    ui_prop_int(TR("Transição"), &g_pt.ease, 0.1f, 0, 60, "%d");
    ui_prop_check(TR("Manter a orientação"), &g_pt.rotation);
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    if (igButton(TR("Travar no intervalo"), V2(bw, 0))) ui_posetime_lock(app, object, PT_ROLES[g_pt.role_index], g_pt.start, g_pt.end, g_pt.ease, g_pt.rotation);
    igSetItemTooltip("%s", TR("Prende a mão ou o pé onde está no quadro de Início até o quadro de Fim; o corpo se ajusta quadro a quadro. Vai como "
                              "keys comuns na camada aditiva Travas: mude o peso dela para misturar ou apague para desfazer."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Alcance"), V2(bw, 0))) ui_posetime_reach(app, object, PT_ROLES[g_pt.role_index], g_pt.radius);
    igSetItemTooltip("%s", TR("Leva a mudança que você fez neste quadro na mão ou no pé (arrastando a alça) para os quadros em volta, diminuindo "
                              "suavemente até o Raio."));
    ui_prop_int(TR("Raio"), &g_pt.radius, 0.1f, 1, 120, "%d");
    if (g_pt.has_last)
        igTextDisabled(TR("Última trava: %d quadros, desliza %.2f cm/s (antes %.2f)"), g_pt.last.frames, g_pt.last.slide_after * 100.0f,
                       g_pt.last.slide_before * 100.0f);
}
