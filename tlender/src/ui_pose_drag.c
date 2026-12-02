// The interface of Pose by dragging (plan item AM5; pose_drag.h is the tool itself): the handles drawn over the
// character in Pose Mode, the mouse on them, the "Pose por arrasto" tab of the 3D view's side panel (N) and the
// actions with undo and Auto Key. Optional (rule 15.0 of the plan): with Preferences > Animation > Pose and motion off,
// or with the tool not turned on in its tab, nothing here draws, takes the mouse or runs, and Pose Mode is exactly
// what it always was. What the tool makes is a plain pose, and with Auto Key plain keyframes on the active layer.
//
// The tool's state (on or off, pins, options) lives here, for the session: nothing of it goes to the file.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "joint_limits.h"
#include "pose_drag.h"
#include "pose_ref.h"
#include "pose_rigout.h"
#include "rig_systems.h"
#include "ui.h"

static struct {
    bool on;            // the tool is turned on (it only acts in Pose Mode, on a rig with a character definition)
    bool inited;
    PoseDrag d;
    char object[TL_BONE_NAME_LEN]; // the armature object the pins belong to
    float floor_world;  // the floor's height in the world (Z)
    int hover;          // the handle under the mouse, -1
    bool pressed;       // the left button went down on a handle
    bool moved;         // and the mouse moved since: a drag (else, on release, a click: the pin toggles)
    bool rotating;
    float press_x, press_y;
    PoseSnap before;    // the pose before the action in progress (what changed is what Auto Key keys)
    PoseRig rig;        // the output on a control rig (pose_rigout.h, plan item AM6)
    bool control_rig;   // the armature posed now is one
    bool respect_ik, bake_bones; // its options (respect_ik starts on)
    // the panel's choices
    int region, reset_kind, finger_side, finger_preset, mirror_mode;
    float finger_weight;
    // the last drag, for the panel
    int last_iterations, last_joints;
    float last_pin_error;
    void (*color_fn)(App*, const Armature*, int handle, ImU32* fill); // AM31: the rig's colors on the handles
    int drawn_view, drawn_panel; // how many times the handles and the tab were drawn (the in-app test reads them)
    int drawn_rig_panel;         // and the tool's section of the rig panel
} g = { .hover = -1, .finger_weight = 1.0f, .respect_ik = true };

static void pd_init(void) {
    if (g.inited) return;
    posedrag_init(&g.d);
    g.inited = true;
}

PoseDrag* ui_posedrag_state(void) {
    pd_init();
    return &g.d;
}

static Armature* pd_armature(App* app) {
    if (!posemotion_enabled()) return NULL;
    return app_pose_armature(app);
}

bool ui_posedrag_available(App* app) { return pd_armature(app) != NULL; }

// The armature the tool acts on now: Pose Mode, the tool on and a character definition on the rig. The pins belong to
// one armature object: another one posed starts without them.
static Armature* pd_active(App* app) {
    Armature* a = g.on ? pd_armature(app) : NULL;
    if (!a || !a->charmap) return NULL;
    pd_init();
    const Object* o = app_mode_object(app);
    if (o && strcmp(g.object, o->name) != 0) {
        snprintf(g.object, sizeof g.object, "%s", o->name);
        posedrag_unpin_all(&g.d);
        if (g.d.dragging) posedrag_end(&g.d, a, a->charmap, false);
    }
    // a control rig is posed through its controls and evaluated with the scene; a plain skeleton directly
    g.control_rig = poserig_is_control_rig(a, a->charmap);
    if (g.control_rig) {
        if (g.rig.scene != &app->scene || g.rig.object != app->edit_object) poserig_init(&g.rig, &app->scene, app->edit_object);
        g.rig.opt.respect_ik = g.respect_ik;
        g.rig.opt.bake_bones = g.bake_bones;
        g.d.hooks = poserig_hooks(&g.rig);
    } else memset(&g.d.hooks, 0, sizeof g.d.hooks);
    // the floor: the world's height under the object, in the armature's space
    mat4 world = o ? object_matrix(o) : mat4_identity(), inv;
    g.d.opt.floor_z = mat4_inverse(world, &inv) ? mat4_mul_point(inv, v3(world.m[12], world.m[13], g.floor_world)).z : g.floor_world;
    return a;
}

bool ui_posedrag_on(App* app) { return pd_active(app) != NULL; }
bool ui_posedrag_switch(void) { return g.on; }

void ui_posedrag_set_on(App* app, bool on) {
    pd_init();
    if (!on && g.d.dragging) {
        Armature* a = pd_armature(app);
        if (a && a->charmap) {
            posedrag_end(&g.d, a, a->charmap, false);
            app_evaluate(app);
        } else g.d.dragging = false;
    }
    g.on = on && posemotion_enabled();
    g.pressed = false;
    g.hover = -1;
}

// --- Actions: each is one undo step and, with Auto Key, keys the bones it changed -------------------------------------------

static bool pd_begin_action(Armature* a) {
    if (g.control_rig) poserig_begin(&g.rig); // the rig's properties too (a snap clears the foot roll)
    return posesnap_take(&g.before, a);
}

// Keys what the action changed (rotation; the location too for a bone that moved), on the active layer, with the Auto
// Key options of the timeline. Returns how many bones were keyed.
static int pd_autokey(App* app, Armature* a) {
    if (!app->autokey) return 0;
    Scene* s = &app->scene;
    static int changed[2048];
    static bool moved[2048];
    int n = posesnap_changed(&g.before, a, changed, moved, 2048), keyed = 0;
    int flags = (app->autokey_available || app->autokey_profile_available ? KEYF_AVAILABLE : 0) | (app->autokey_replace ? KEYF_REPLACE : 0) |
                (app->autokey_needed ? KEYF_NEEDED : 0);
    bool locked = false;
    for (int i = 0; i < n && i < 2048; i++) {
        // on a control rig only the controls are keyed (and the deform bones when the pose was baked on them): the
        // rig's own evaluation writes on some inner bones
        if (g.control_rig && !poserig_keyable(a, changed[i], g.bake_bones)) continue;
        int r = anim_key_bone(s, app->edit_object, changed[i], (float)s->frame_current, KEY_ROT | (moved[i] ? KEY_LOC : 0), s->layer_active, flags);
        if (r == -1) locked = true;
        else if (r > 0) keyed++;
    }
    // the rig's properties the action changed (the foot roll a snap clears) are keyed with the pose
    int props[64], np = g.control_rig ? poserig_changed_props(&g.rig, props, 64) : 0;
    for (int i = 0; i < np && i < 64; i++) {
        const CustomProp* p = &s->rig.props[props[i]];
        anim_key_prop(s, app->edit_object, p->bone, p->name, p->value, (float)s->frame_current, s->layer_active);
    }
    if (locked) app_set_status(app, TR("A camada '%s' está travada"), s->layers[s->layer_active].name);
    return keyed;
}

static void pd_end_action(App* app, Armature* a, const char* undo_label) {
    app_evaluate(app);
    pd_autokey(app, a);
    undo_push(app, undo_label);
}

// The rig gets what the tool needs: a character definition (Analyze Rig) with the human limits and masses.
bool ui_posedrag_prepare(App* app) {
    Armature* a = pd_armature(app);
    if (!a) return false;
    // a rig without a map, or with one made before its rig system was recognized, is analyzed (hand-picked roles stay)
    if ((!a->charmap || charmap_outdated(a, a->charmap)) && !ui_charmap_analyze(app, a, NULL)) return false;
    CharMap* m = a->charmap;
    int limited = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) limited += m->roles[r].has_limit;
    bool changed = false;
    if (!limited) changed = charlimit_preset_human(m) > 0 || changed;
    if (m->mass_source == CMS_NONE) changed = charmass_preset_human(m) > 0 || changed;
    if (changed) undo_push(app, N_("Preparar personagem"));
    return charmap_bone(a, m, CR_HIPS) >= 0;
}

static bool pd_drag_begin(App* app, int handle, bool rotate) {
    Armature* a = pd_active(app);
    if (!a || !pd_begin_action(a)) return false;
    return posedrag_begin(&g.d, a, a->charmap, handle, rotate);
}

static void pd_drag_update(App* app, vec3 target, const float rot[4]) {
    Armature* a = pd_active(app);
    if (!a || !g.d.dragging) return;
    posedrag_update(&g.d, a, a->charmap, target, rot);
    g.last_iterations = g.d.result.iterations;
    g.last_joints = g.d.joints;
    g.last_pin_error = (float)g.d.result.pin_error;
    app_evaluate(app);
}

static void pd_drag_end(App* app, bool keep) {
    Armature* a = pd_armature(app);
    if (!a || !a->charmap || !g.d.dragging) {
        g.d.dragging = false;
        return;
    }
    posedrag_end(&g.d, a, a->charmap, keep);
    if (keep) pd_end_action(app, a, N_("Pose por arrasto"));
    else {
        if (g.control_rig) poserig_cancel(&g.rig);
        app_evaluate(app);
    }
}

// A whole drag at once (what the mouse does in three steps): the handle goes to `target` (armature space), or with
// rot (armature space) turns to it in place.
bool ui_posedrag_drag(App* app, int handle, vec3 target, const float rot[4]) {
    if (!pd_drag_begin(app, handle, rot != NULL)) return false;
    pd_drag_update(app, target, rot);
    pd_drag_end(app, true);
    return true;
}

// The limbs (and the auto-rig's spine) the rig has in IK go to FK, keeping the pose: one undo step; with Auto Key the
// controls and the rig's IK/FK properties are keyed. Returns how many properties changed.
int ui_posedrag_limbs_to_fk(App* app) {
    Armature* a = pd_active(app);
    if (!a || !g.control_rig || !pd_begin_action(a)) return 0;
    int n = poserig_limbs_to_fk(&g.rig, a, a->charmap);
    if (!n) return 0;
    pd_end_action(app, a, N_("Passar membros para FK"));
    app_set_status(app, TR("%d membros passados para FK, a pose mantida"), n);
    return n;
}

void ui_posedrag_rig_options(bool** respect_ik, bool** bake_bones) {
    *respect_ik = &g.respect_ik;
    *bake_bones = &g.bake_bones;
}

const PoseRig* ui_posedrag_rig(App* app) { return pd_active(app) && g.control_rig ? &g.rig : NULL; }

// on: 1 pins, 0 frees, -1 toggles. Returns the handle's state afterwards.
bool ui_posedrag_pin(App* app, int handle, int on) {
    Armature* a = pd_active(app);
    if (!a || handle < 0 || handle >= PH_COUNT) return false;
    bool want = on < 0 ? !g.d.pin[handle] : on != 0;
    if (!posedrag_set_pin(&g.d, a, a->charmap, handle, want)) return false;
    app_set_status(app, want ? TR("%s: preso") : TR("%s: solto"), TR(posehandle_name(handle)));
    return g.d.pin[handle];
}

int ui_posedrag_pin_feet(App* app) {
    Armature* a = pd_active(app);
    return a ? posedrag_pin_feet(&g.d, a, a->charmap) : 0;
}

void ui_posedrag_unpin_all(App* app) {
    (void)app;
    pd_init();
    posedrag_unpin_all(&g.d);
}

int ui_posedrag_mirror(App* app, int mode) {
    Armature* a = pd_active(app);
    if (!a || !pd_begin_action(a)) return 0;
    int n = posedrag_mirror_pose(a, a->charmap, mode);
    pd_end_action(app, a, mode == PMIR_FLIP ? N_("Inverter a pose") : N_("Espelhar a pose"));
    app_set_status(app, TR("%d ossos espelhados"), n);
    return n;
}

// The channels of the region's bones as they are at the last keyframe before the current frame. Returns how many
// bones changed; 0 when there is no key before.
static int pd_reset_to_previous_key(App* app, Armature* a, int region) {
    Scene* s = &app->scene;
    AnimFilter f = app_anim_filter(app);
    f.selected_only = false;
    f.all_bones = true;
    f.object = app->edit_object;
    f.layer = -1;
    float fr;
    if (!anim_adjacent_key(s, &f, (float)s->frame_current, -1, &fr)) return 0;
    static PoseSnap now, then;
    if (!posesnap_take(&now, a)) return 0;
    anim_evaluate_scene(s, fr);
    bool ok = posesnap_take(&then, a);
    anim_evaluate_scene(s, (float)s->frame_current);
    posesnap_restore(&now, a); // what was not keyed stays as posed
    int n = 0;
    for (int r = CR_NONE + 1; ok && r < CR_COUNT; r++) {
        int b = poseregion_has_role(region, r) ? charmap_control(a, a->charmap, r) : -1;
        if (b < 0 || b >= then.count) continue;
        a->bones[b].loc = then.loc[b];
        memcpy(a->bones[b].quat, then.quat[b], sizeof then.quat[b]);
        n++;
    }
    armature_update(a);
    return n;
}

// kind: PRS_REFERENCE, PRS_REST or 2 (the last keyframe before this frame).
int ui_posedrag_reset(App* app, int region, int kind) {
    Armature* a = pd_active(app);
    if (!a || !pd_begin_action(a)) return 0;
    int n = kind == 2 ? pd_reset_to_previous_key(app, a, region) : posedrag_reset(a, a->charmap, region, kind);
    if (!n) {
        app_set_status(app, "%s", kind == 2 ? TR("Não há keyframe antes deste quadro") : TR("Nenhum osso desta região no mapa"));
        return 0;
    }
    pd_end_action(app, a, N_("Reset da pose"));
    app_set_status(app, TR("%s: %d ossos"), TR(poseregion_name(region)), n);
    return n;
}

int ui_posedrag_fingers(App* app, int side, int preset, float weight) {
    Armature* a = pd_active(app);
    if (!a || !pd_begin_action(a)) return 0;
    int n = posedrag_fingers(a, a->charmap, side, preset, weight);
    if (!n) {
        app_set_status(app, "%s", TR("O mapa deste rig não tem dedos"));
        return 0;
    }
    pd_end_action(app, a, N_("Dedos"));
    app_set_status(app, TR("%s: %d ossos"), TR(fingerpreset_name(preset)), n);
    return n;
}

void ui_posedrag_draw_counts(int* view, int* panel) {
    *view = g.drawn_view;
    *panel = g.drawn_panel;
}

// --- The handles in the view -------------------------------------------------------------------------------------------------

void ui_posedrag_set_color_fn(void (*fn)(App*, const Armature*, int, ImU32*)) { g.color_fn = fn; }

// --- The rig's controls and the character picker (plan item AM31) -------------------------------------------------------------

// The color the rig gives the control that poses a handle (its bone color set), as the handle's color. False when the
// control has the default colors: the handle keeps the tool's own (warm left, cool right, yellow middle).
bool ui_posedrag_handle_color(App* app, int handle, unsigned* rgba) {
    Armature* a = pd_active(app);
    int role = a ? posehandle_role(a->charmap, handle) : CR_NONE;
    if (role == CR_NONE) return false;
    int b = g.control_rig ? poserig_control(a, a->charmap, role) : charmap_control(a, a->charmap, role);
    float normal[3], select[3], active[3];
    if (b < 0 || !bone_display_colors(&a->bones[b], true, normal, select, active)) return false;
    *rgba = COL32(normal[0] * 255.0f, normal[1] * 255.0f, normal[2] * 255.0f, 235);
    return true;
}

// The handle a bone answers to: the handle of its role (by the skeleton bone or by its control), the hips for the
// control that carries the body, the hand or the foot for a limb's IK control, the elbow or the knee for its pole.
int ui_posedrag_handle_of_bone(App* app, const Armature* a, int bone) {
    if (!pd_active(app) || a != pd_armature(app) || bone < 0 || bone >= a->bone_count) return -1;
    int h = posehandle_of_role(charmap_role_of_bone(a->charmap, a->bones[bone].name));
    if (h < 0 && g.control_rig) h = poserig_handle_of_control(a, a->charmap, bone);
    return h >= 0 && posehandle_role(a->charmap, h) != CR_NONE ? h : -1;
}

// The character picker's Alt + click on a bone's button: the pin of its handle toggles. False (the click is the
// picker's, as always) when the tool is off or the bone has no handle.
bool ui_posedrag_picker_click(App* app, Armature* a, int bone) {
    int h = ui_posedrag_handle_of_bone(app, a, bone);
    if (h < 0) return false;
    ui_posedrag_pin(app, h, -1);
    return true;
}

// The same for a button of a picker layout: its first bone (the names are one per line).
bool ui_posedrag_picker_click_button(App* app, Armature* a, const PickerButton* button) {
    char name[TL_BONE_NAME_LEN];
    size_t n = 0;
    while (button->bones[n] && button->bones[n] != 10 && n + 1 < sizeof name) n++;
    memcpy(name, button->bones, n);
    name[n] = 0;
    return ui_posedrag_picker_click(app, a, armature_find_bone(a, name));
}

bool ui_posedrag_picker_pinned(App* app, const Armature* a, int bone) {
    if (!g.on) return false;
    int h = ui_posedrag_handle_of_bone(app, a, bone);
    return h >= 0 && g.d.pin[h];
}

// The rig panel (the side panel's "Painel de rig" tab): the tool's switch and what it does with this rig's IK.
void ui_posedrag_rig_panel(App* app) {
    Armature* a = pd_armature(app);
    if (!a) return;
    pd_init();
    g.drawn_rig_panel++;
    igSeparatorText(TR("Pose por arrasto"));
    bool on = g.on;
    if (igCheckbox(TR("Alças de pose por arrasto"), &on)) ui_posedrag_set_on(app, on);
    igSetItemTooltip("%s", TR("Liga as alças da ferramenta Pose por arrasto (as opções ficam na aba Pose por arrasto). Com ela ligada, Alt + clique num "
                              "botão do Seletor de personagem prende ou solta a alça daquele controle."));
    if (pd_active(app) && g.control_rig) {
        ui_prop_check(TR("Respeitar IK do rig"), &g.respect_ik);
        int in_ik = poserig_ik_limb_count(&g.rig, a, a->charmap);
        if (in_ik && igButton(TR("Passar membros para FK"), V2(-1.0f, 0))) ui_posedrag_limbs_to_fk(app);
    }
}

int ui_posedrag_rig_panel_drawn(void) { return g.drawn_rig_panel; }

// A handle's place in the world; false when the map has no bone for it.
bool ui_posedrag_handle_world(App* app, int handle, vec3* out) {
    Armature* a = pd_active(app);
    const Object* o = app_mode_object(app);
    vec3 p;
    if (!a || !o || !posedrag_handle_place(a, a->charmap, handle, &p, NULL)) return false;
    *out = mat4_mul_point(object_matrix(o), p);
    return true;
}

static float handle_radius(App* app, int handle) { return (posehandle_is_hint(handle) ? 5.0f : 8.0f) * app->ui_scale; }

static int handle_at(App* app, float mx, float my) {
    int best = -1;
    float best_d = 1e30f;
    for (int h = 0; h < PH_COUNT; h++) {
        vec3 w;
        float sx, sy;
        if (!ui_posedrag_handle_world(app, h, &w) || !view3d_project(&app->view, w, &sx, &sy)) continue;
        float d = hypotf(sx - mx, sy - my), r = handle_radius(app, h) + 3.0f * app->ui_scale;
        if (d <= r && d < best_d) best = h, best_d = d;
    }
    return best;
}

// The mouse on the handles (input.c calls it before the view's other tools). True when the tool took the event.
bool ui_posedrag_input(App* app, float mx, float my, bool hover, bool keys_ok) {
    Armature* a = pd_active(app);
    if (!a || app->view.modal != MODAL_NONE) {
        g.pressed = false;
        g.hover = -1;
        return false;
    }
    ImGuiIO* io = igGetIO_Nil();
    const Object* o = app_mode_object(app);
    if (!g.pressed) {
        g.hover = hover ? handle_at(app, mx, my) : -1;
        if (g.hover >= 0 && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) { // the handle's own menu (ui_pose_modes.c)
            ui_posedrag_handle_menu_open(g.hover);
            return true;
        }
        bool nav = io->KeyAlt && app->prefs.emulate_3button; // Alt + drag is the view's orbit there
        if (g.hover < 0 || nav || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return false;
        g.pressed = true;
        g.moved = false;
        g.rotating = io->KeyAlt;
        g.press_x = mx, g.press_y = my;
        return true;
    }
    int h = g.hover;
    if (g.moved && (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || (keys_ok && igIsKeyPressed_Bool(ImGuiKey_Escape, false)))) {
        pd_drag_end(app, false);
        g.pressed = false;
        app_set_status(app, "%s", TR("Cancelado"));
        return true;
    }
    float dx = mx - g.press_x, dy = my - g.press_y;
    if (!g.moved && hypotf(dx, dy) > 3.0f * app->ui_scale) {
        g.moved = pd_drag_begin(app, h, g.rotating);
        if (!g.moved) g.pressed = false;
    }
    mat4 world = o ? object_matrix(o) : mat4_identity(), inv;
    if (g.moved && g.d.dragging && mat4_inverse(world, &inv)) {
        if (g.rotating) {
            // the handle turns about the line of sight by how far the mouse went around it
            vec3 center = mat4_mul_point(world, g.d.start_pos[h]);
            float cx, cy;
            if (view3d_project(&app->view, center, &cx, &cy)) {
                float a0 = atan2f(g.press_y - cy, g.press_x - cx), a1 = atan2f(my - cy, mx - cx);
                vec3 axis = v3_norm(mat4_mul_dir(inv, app->view.forward));
                float turn[4], rot[4];
                quat_from_axis_angle(axis, a1 - a0, turn);
                quat_mul(turn, g.d.start_rot[h], rot);
                quat_normalize(rot);
                pd_drag_update(app, g.d.start_pos[h], rot);
            }
        } else {
            // the handle follows the mouse on the plane that faces the view through where it started
            vec3 start = mat4_mul_point(world, g.d.start_pos[h]), ro, rd;
            view3d_ray(&app->view, mx, my, &ro, &rd);
            float denom = v3_dot(rd, app->view.forward);
            if (fabsf(denom) > 1e-6f) {
                float t = v3_dot(v3_sub(start, ro), app->view.forward) / denom;
                pd_drag_update(app, mat4_mul_point(inv, v3_add(ro, v3_scale(rd, t))), NULL);
            }
        }
    }
    if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        ui_posedrag_set_active_handle(h); // the one the Channel Box shows
        if (g.moved) pd_drag_end(app, true);
        else ui_posedrag_pin(app, h, -1); // a click: the pin
        g.pressed = false;
    }
    return true;
}

void ui_posedrag_viewport(App* app, ImDrawList* dl) {
    Armature* a = pd_active(app);
    if (!a) return;
    g.drawn_view++;
    ui_posedrag_handle_menu_draw(app);
    float sc = app->ui_scale;
    for (int h = 0; h < PH_COUNT; h++) {
        vec3 w;
        float sx, sy;
        if (!ui_posedrag_handle_world(app, h, &w) || !view3d_project(&app->view, w, &sx, &sy)) continue;
        float r = handle_radius(app, h);
        bool hot = h == g.hover || (g.d.dragging && h == g.d.handle);
        // left warm, right cool, the middle light: the usual colors of a rig's sides
        int side = h == PH_HAND_L || h == PH_FOOT_L || h == PH_ELBOW_L || h == PH_KNEE_L ? 1 : h == PH_HAND_R || h == PH_FOOT_R || h == PH_ELBOW_R || h == PH_KNEE_R ? 2 : 0;
        ImU32 fill = side == 1 ? COL32(240, 110, 80, 230) : side == 2 ? COL32(80, 150, 240, 230) : COL32(240, 220, 110, 230);
        unsigned rig_color;
        if (ui_posedrag_handle_color(app, h, &rig_color)) fill = rig_color; // the color the rig gives the control (AM31)
        if (g.color_fn) g.color_fn(app, a, h, &fill);
        if (hot) r *= 1.3f;
        if (g.d.pin[h]) {
            // a pinned handle: a square with a dark rim (the padlock)
            ImDrawList_AddRectFilled(dl, V2(sx - r, sy - r), V2(sx + r, sy + r), fill, 2.0f * sc, 0);
            ImDrawList_AddRect(dl, V2(sx - r, sy - r), V2(sx + r, sy + r), COL32(20, 20, 20, 255), 2.0f * sc, 2.0f * sc, 0);
            ImDrawList_AddRectFilled(dl, V2(sx - 0.35f * r, sy - 0.35f * r), V2(sx + 0.35f * r, sy + 0.35f * r), COL32(20, 20, 20, 255), 0.0f, 0);
        } else {
            ImDrawList_AddCircleFilled(dl, V2(sx, sy), r, fill, 20);
            ImDrawList_AddCircle(dl, V2(sx, sy), r, hot ? COL32(255, 255, 255, 255) : COL32(20, 20, 20, 220), 20, 1.5f * sc);
        }
        if (h == g.hover && !g.pressed) {
            const char* name = TR(posehandle_name(h));
            ImDrawList_AddText_Vec2(dl, V2(sx + r + 5.0f * sc, sy - igGetTextLineHeight() * 0.5f), g_theme.viewport_text, name, NULL);
        }
    }
}

// --- The side panel's tab ----------------------------------------------------------------------------------------------------

void ui_posedrag_sidebar_body(App* app) {
    Armature* a = pd_armature(app);
    if (!a) return;
    pd_init();
    g.drawn_panel++;
    bool on = g.on;
    if (igCheckbox(TR("Pose por arrasto"), &on)) ui_posedrag_set_on(app, on);
    igSetItemTooltip("%s", TR("Liga as alças do personagem na vista 3D: arraste a mão, o pé, o quadril, o peito ou a cabeça e o corpo acompanha. "
                              "Clique numa alça para prender ou soltar. Alt + arrastar gira a alça no lugar. O resultado é uma pose comum."));
    if (!a->charmap || charmap_bone(a, a->charmap, CR_HIPS) < 0) {
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Este rig ainda não tem definição de personagem (o que cada osso é). Ela é feita uma vez e fica no rig."));
        igPopTextWrapPos();
        if (igButton(TR("Preparar personagem"), V2(-1.0f, 0))) {
            if (ui_posedrag_prepare(app) && charmap_missing_main(a->charmap, NULL, 0) == 0) ui_posedrag_set_on(app, true);
            else if (a->charmap) ui_charmap_screen_guide_start(app, app->edit_object); // not recognized: the guide asks for 7 bones
            else app_set_status(app, "%s", TR("Não achei o quadril deste rig; confira a Definição de personagem na aba Dados"));
        }
        igSetItemTooltip("%s", TR("Reconhece o rig (Auto-Rig Pro, Rigify, Mixamo, Unreal, VRoid, Character Creator, Daz, Biped e outros), põe os limites "
                                  "humanos nas juntas e as massas padrão. Se não reconhecer, abre o guia: você clica em 7 ossos e o resto é completado."));
        if (igButton(TR("Definir passo a passo..."), V2(-1.0f, 0))) ui_charmap_screen_guide_start(app, app->edit_object);
        return;
    }
    {
        int missing = charmap_missing_main(a->charmap, NULL, 0);
        int sys = rigsys_from_code(a->charmap->convention);
        if (sys != RIGSYS_NONE) igTextDisabled(TR("Rig: %s"), rigsys_name(sys));
        if (missing) {
            igPushTextWrapPos(0.0f);
            igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, TR("Faltam %d papéis principais: o arrasto pode sair errado."), missing);
            igPopTextWrapPos();
            if (igButton(TR("Definir passo a passo..."), V2(-1.0f, 0))) ui_charmap_screen_guide_start(app, app->edit_object);
        }
    }
    if (!g.on) return;
    PoseDragOptions* o = &g.d.opt;
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    igSeparatorText(TR("Pinos"));
    if (igButton(TR("Travar os dois pés"), V2(bw, 0))) ui_posedrag_pin_feet(app);
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Soltar tudo"), V2(bw, 0))) ui_posedrag_unpin_all(app);
    int pins = posedrag_pin_count(&g.d);
    if (pins) {
        char list[256] = "";
        for (int h = 0; h < PH_COUNT; h++) {
            if (!g.d.pin[h]) continue;
            size_t len = strlen(list);
            snprintf(list + len, sizeof list - len, "%s%s", len ? ", " : "", TR(posehandle_name(h)));
        }
        igPushTextWrapPos(0.0f);
        igTextDisabled(TR("Presos: %s"), list);
        igPopTextWrapPos();
    }
    igSeparatorText(TR("Opções"));
    ui_prop_check(TR("Pés no chão"), &o->feet_on_floor);
    igSetItemTooltip("%s", TR("O pé que está no chão fica plantado enquanto outra parte é arrastada, e nenhum pé desce abaixo do chão."));
    if (o->feet_on_floor) ui_prop_float(TR("Altura do chão"), &g.floor_world, 0.01f, -1000.0f, 1000.0f, "%.3f m");
    ui_prop_check(TR("Tronco firme"), &o->steady_torso);
    igSetItemTooltip("%s", TR("Arrastando um pé ou uma mão, o quadril e o peito mantêm a direção que tinham e o membro dobra; o tronco só gira o que a mão "
                              "precisar para chegar. Desligado, o corpo inteiro pode girar para alcançar."));
    ui_prop_check(TR("Espelho ao vivo"), &o->mirror);
    igSetItemTooltip("%s", TR("A alça do outro lado acompanha a que você arrasta, espelhada em X."));
    ui_prop_check(TR("Limites das juntas"), &o->limits);
    igSetItemTooltip("%s", TR("As juntas respeitam os limites da Definição de personagem (o joelho e o cotovelo só dobram para um lado)."));
    ui_prop_check(TR("Equilíbrio"), &o->balance);
    igSetItemTooltip("%s", TR("Mantém o centro de massa sobre os pés plantados."));
    ui_prop_check(TR("Dedos acompanham"), &o->fingers);
    igSetItemTooltip("%s", TR("Os dedos também cedem quando a mão é arrastada. Desligado, eles ficam como estão."));

    if (g.control_rig) {
        igSeparatorText(TR("Rig de controle"));
        ui_prop_check(TR("Respeitar IK do rig"), &g.respect_ik);
        igSetItemTooltip("%s", TR("Um membro que o rig tem em IK continua em IK: a ferramenta move o controle de IK e o polo. Desligado, só os "
                                  "controles FK recebem a pose e o membro em IK fica como está."));
        ui_prop_check(TR("Assar nos ossos"), &g.bake_bones);
        igSetItemTooltip("%s", TR("Além dos controles, os ossos de deformação recebem a pose nos próprios canais (e as keys, com o Auto Key), para "
                                  "a pose valer sem o rig de controle."));
        int in_ik = poserig_ik_limb_count(&g.rig, a, a->charmap);
        if (in_ik) {
            igTextDisabled(TR("Membros em IK no rig: %d"), in_ik);
            if (!a->autorig_rig) {
                igPushTextWrapPos(0.0f);
                igTextDisabled("%s", TR("A ferramenta ainda não move o IK deste rig: passe os membros para FK para posar por arrasto."));
                igPopTextWrapPos();
            }
            if (igButton(TR("Passar membros para FK"), V2(-1.0f, 0))) ui_posedrag_limbs_to_fk(app);
            igSetItemTooltip("%s", TR("Põe em FK os membros que o rig tem em IK, mantendo a pose que ele mostra."));
        }
    }

    igSeparatorText(TR("Espelhar a pose"));
    static const char* const mirror_names[PMIR_COUNT] = { N_("Esquerda para a direita"), N_("Direita para a esquerda"), N_("Inverter a pose inteira") };
    const char* mi[PMIR_COUNT];
    for (int i = 0; i < PMIR_COUNT; i++) mi[i] = TR(mirror_names[i]);
    ui_prop_combo(TR("Modo"), &g.mirror_mode, mi, PMIR_COUNT);
    if (igButton(TR("Espelhar"), V2(-1.0f, 0))) ui_posedrag_mirror(app, g.mirror_mode);

    igSeparatorText(TR("Reset por região"));
    const char* ri[PRG_COUNT];
    for (int i = 0; i < PRG_COUNT; i++) ri[i] = TR(poseregion_name(i));
    ui_prop_combo(TR("Região"), &g.region, ri, PRG_COUNT);
    if (a->active >= 0 && a->active < a->bone_count) { // the region of the active bone, one click away
        int role = charmap_role_of_bone(a->charmap, a->bones[a->active].name);
        if (role != CR_NONE && igSmallButton(TR("Região do osso ativo"))) g.region = poseregion_of_role(role);
    }
    float tw = (igGetContentRegionAvail().x - 2.0f * igGetStyle()->ItemSpacing.x) / 3.0f;
    if (igButton(TR("Referência"), V2(tw, 0))) ui_posedrag_reset(app, g.region, PRS_REFERENCE);
    igSetItemTooltip("%s", TR("Os ossos da região voltam à pose de referência (pose T)."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Descanso"), V2(tw, 0))) ui_posedrag_reset(app, g.region, PRS_REST);
    igSetItemTooltip("%s", TR("Os ossos da região voltam à pose de descanso do rig."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Key anterior"), V2(tw, 0))) ui_posedrag_reset(app, g.region, 2);
    igSetItemTooltip("%s", TR("Os ossos da região voltam à pose do último keyframe antes deste quadro."));

    igSeparatorText(TR("Dedos"));
    static const char* const side_names[3] = { N_("As duas mãos"), N_("Mão esquerda"), N_("Mão direita") };
    const char* si[3];
    for (int i = 0; i < 3; i++) si[i] = TR(side_names[i]);
    ui_prop_combo(TR("Mão"), &g.finger_side, si, 3);
    ui_prop_slider_float(TR("Peso"), &g.finger_weight, 0.0f, 1.0f, "%.2f");
    for (int p = 0; p < FGP_COUNT; p++) {
        if (p % 3) igSameLine(0.0f, -1.0f);
        if (igButton(TR(fingerpreset_name(p)), V2(tw, 0))) ui_posedrag_fingers(app, g.finger_side, p, g.finger_weight);
    }
    ui_posetime_section(app, app->edit_object); // plan item AM29: locks in time and Reach
    igSeparator();
    igPushTextWrapPos(0.0f);
    igTextDisabled("%s", app->autokey ? TR("Auto Key ligado: cada arrasto põe keyframes nos ossos que mexeu, na camada ativa.")
                                      : TR("Auto Key desligado: a pose fica sem keyframes até você inserir (I)."));
    if (g.last_joints)
        igTextDisabled(TR("Último arrasto: %d juntas, %d iterações, pinos a %.3f mm"), g.last_joints, g.last_iterations, g.last_pin_error * 1000.0f);
    igPopTextWrapPos();
}
