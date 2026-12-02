// Viewport and global keyboard/mouse handling. Every keyboard shortcut goes through the keymap (keymap.h), which
// the user can rebind in Edit > Preferences; mouse navigation follows the Input preferences.
#include <math.h>
#include <stdlib.h>

#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app_simbrush.h"
#include "cmd_line.h"
#include "test_log.h"

#include "platform.h"
#include "interface_preset.h"
#include "object_ops.h"
#include "ui_profile.h"
#include "anim.h"
#include "anim_ui.h"
#include "app.h"
#include "gpencil_draw.h"
#include "gpencil_timeline.h"
#include "gpencil_ux.h"
#include "crashlog.h"
#include "app_camera.h"
#include "charmap.h"
#include "app_collections.h"
#include "app_retopo.h"
#include "app_lighting.h"
#include "app_destruction.h"
#include "app_face.h"
#include "app_merge.h"
#include "app_hs.h"
#include "app_sculpt.h"
#include "app_texpaint.h"
#include "app_meshtool.h"
#include "docs.h"
#include "ui.h"
#include "ui_anim_visual.h"
#include "curve_edit.h"
#include "edit.h"
#include "manip.h"
#include "mesh_select.h"
#include "app_animtl.h"

void ui_precision_modal(void); // ui_input.c: Shift slows the modal that owns the mouse
void ui_wrap_request(float x0, float y0, float x1, float y1); // ui_input.c: the continuous grab

static int s_nav_button = -1;
static bool s_nav_zoom_x;   // the zoom drag of the Alt styles also reads the horizontal motion (Maya's Alt+right drag)
// Fly navigation (NAV_STYLE_FLY): the right button is pressed (pending: a click opens the context menu) or flying
enum { FLY_NONE = 0, FLY_PENDING, FLY_ACTIVE };
static int s_fly;
static float s_fly_moved, s_fly_x, s_fly_y;
static bool s_nav_pivot_ok; // Orbit Around Selection: pivot captured when the drag started
static vec3 s_nav_pivot;
static bool s_tool_drag;    // a transform tool drag: releasing the button confirms
static bool s_manip_moved;  // a manipulator drag moved: a click without motion changes nothing
static float s_press_x, s_press_y;

bool ui_field_hovered_recently(void); // ui_clip.c
bool ui_ap_hovered_recently(void);    // ui_animprop.c

static bool is_digit_key(int k) { return k >= ImGuiKey_0 && k <= ImGuiKey_9; }

static bool chord_pressed(const App* app, KmChord c, bool repeat, bool ignore_mods) {
    if (!c.key) return false;
    ImGuiIO* io = igGetIO_Nil();
    uint8_t mods = (uint8_t)((io->KeyCtrl ? KM_MOD_CTRL : 0) | (io->KeyShift ? KM_MOD_SHIFT : 0) |
                             (io->KeyAlt ? KM_MOD_ALT : 0));
    if (!ignore_mods && mods != c.mods) return false;
    // Ctrl+C / Ctrl+V over a number or color field copy and paste its value (ui_clip.c), as in Blender
    if ((c.key == ImGuiKey_C || c.key == ImGuiKey_V) && (c.mods & KM_MOD_CTRL) && ui_field_hovered_recently()) return false;
    // I / Alt+I / Shift+Alt+I and Ctrl+D / Ctrl+Alt+D over an animatable field key it and drive it (ui_animprop.c)
    if ((c.key == ImGuiKey_I || (c.key == ImGuiKey_D && (c.mods & KM_MOD_CTRL))) && ui_ap_hovered_recently()) return false;
    // Modal keys ignore Ctrl and Alt (Ctrl snaps meanwhile) but not Shift: X is an axis, Shift+X a plane.
    if (ignore_mods && (mods & KM_MOD_SHIFT) != (c.mods & KM_MOD_SHIFT)) return false;
    // Emulate Numpad: the number row belongs to the numpad keys, like in Blender (1/2/3 no longer switch
    // the mesh select mode).
    if (app->prefs.emulate_numpad && is_digit_key(c.key)) return false;
    if (igIsKeyPressed_Bool((ImGuiKey)c.key, repeat)) return true;
    if (app->prefs.emulate_numpad && c.key >= ImGuiKey_Keypad0 && c.key <= ImGuiKey_Keypad9)
        return igIsKeyPressed_Bool((ImGuiKey)(ImGuiKey_0 + (c.key - ImGuiKey_Keypad0)), repeat);
    return false;
}

static bool input_action_raw(App* app, int action);
static int s_action_frame = -1; // the last frame a keymap action ran (the test record's keys that did nothing)

// With "echo all" on (the command history, cmd_line.h), a command run by its key is listed there too.
bool input_action(App* app, int action) {
    bool injected = action >= 0 && app->inject_action == action; // from a menu: listed when it was picked
    bool hit = input_action_raw(app, action);
    if (hit) s_action_frame = igGetFrameCount();
    if (hit && !injected && keymap_action_context((KmAction)action) != KMC_MODAL) {
        if (app->prefs.echo_all_commands) cmd_history_add('k', keymap_action_id((KmAction)action), keymap_action_label((KmAction)action));
        else test_log_command('k', keymap_action_id((KmAction)action), keymap_action_label((KmAction)action)); // the record alone
    }
    return hit;
}

// The test record (test_log.h): a key pressed over the editors that ran no command by the next frame is written as a
// key that did nothing. Only with the record on; the modifiers alone and the keys typed in a text field don't count.
static void dead_keys_track(bool keys_ok) {
    static char pending[64];
    static int pending_frame = -1;
    if (!test_log_on()) {
        pending[0] = '\0';
        return;
    }
    int frame = igGetFrameCount();
    if (pending[0] && frame > pending_frame) { // last frame's key: did anything run then or now?
        if (s_action_frame < pending_frame) test_log_dead_key(pending);
        pending[0] = '\0';
    }
    if (!keys_ok) return;
    ImGuiIO* io = igGetIO_Nil();
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++) {
        if (k >= ImGuiKey_MouseLeft && k <= ImGuiKey_MouseWheelY) continue;
        if (keymap_is_modifier_key(k) || !igIsKeyPressed_Bool((ImGuiKey)k, false)) continue;
        KmChord c = { k, (uint8_t)((io->KeyCtrl ? KM_MOD_CTRL : 0) | (io->KeyShift ? KM_MOD_SHIFT : 0) | (io->KeyAlt ? KM_MOD_ALT : 0)) };
        keymap_format_chord(c, pending, sizeof pending);
        pending_frame = frame;
        break;
    }
}

static bool input_action_raw(App* app, int action) {
    if (action >= 0 && app->inject_action == action) { // run from Quick Favorites or the F3 search
        app->inject_action = -1;
        return true;
    }
    if (app->keymap_capturing || action < 0 || action >= KM_ACTION_COUNT) return false;
    bool repeat = keymap_action_repeats((KmAction)action);
    // Modal keys ignore modifiers: Ctrl snaps while the transform runs.
    bool modal = keymap_action_context((KmAction)action) == KMC_MODAL;
    for (int s = 0; s < KM_SLOTS; s++)
        if (chord_pressed(app, app->prefs.keymap.chord[action][s], repeat, modal)) {
            // Sculpt Mode and Texture Paint win over a generic viewport key on the same chord (as Blender's keymap
            // order): a preset may give the viewport a letter a brush already uses
            bool paints = app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT || app->mode == MODE_SCULPT_CURVES;
            bool gp = app->mode == MODE_PAINT_GPENCIL, gpe = app->mode == MODE_EDIT_GPENCIL;
            if ((app->mode == MODE_SCULPT || app->mode == MODE_TEXTURE_PAINT || paints || gp || gpe) &&
                keymap_action_context((KmAction)action) == KMC_VIEW3D) {
                KmContext mc = app->mode == MODE_SCULPT ? KMC_SCULPT : app->mode == MODE_TEXTURE_PAINT ? KMC_TEXPAINT
                               : gp ? KMC_GPENCIL : gpe ? KMC_GPENCIL_EDIT : KMC_PAINT;
                KmChord c = app->prefs.keymap.chord[action][s];
                bool shadowed = false;
                for (int b = 0; b < KM_ACTION_COUNT && !shadowed; b++)
                    if (keymap_action_context((KmAction)b) == mc)
                        for (int t = 0; t < KM_SLOTS; t++)
                            shadowed |= app->prefs.keymap.chord[b][t].key == c.key && app->prefs.keymap.chord[b][t].mods == c.mods;
                if (shadowed) continue;
            }
            // For crash and bug reports: once per action and frame (several places may test the same action)
            static int logged_action = -1, logged_frame = -1;
            if (logged_action != action || logged_frame != igGetFrameCount()) {
                char chord[64];
                keymap_display_chord(app->prefs.keymap.chord[action][s], chord, sizeof chord);
                tl_log_action("atalho: %s (%s)", keymap_action_id((KmAction)action), chord);
                logged_action = action;
                logged_frame = igGetFrameCount();
            }
            return true;
        }
    return false;
}

static void global_shortcuts(App* app, ImGuiIO* io) {
    if (io->WantTextInput) return;
    Scene* s = &app->scene;
    if (input_action(app, KM_RENDER_IMAGE)) app_render_start(app);
    if (input_action(app, KM_RENDER_ANIMATION)) app_render_animation(app);
    if (input_action(app, KM_RENDER_VIEW)) app->show_render = !app->show_render;
    if (input_action(app, KM_PREFERENCES)) app->show_prefs = !app->show_prefs;
    if (input_action(app, KM_WORKSPACE_NEXT)) ui_cycle_workspace(app, 1);
    for (int i = 0; i < 5; i++) // the menu sets of the profile's menu bar (Maya: F2..F6)
        if (input_action(app, KM_MENU_SET_1 + i) && i < ui_menus_set_count(app)) ui_menus_set_pick(app, i);
    if (input_action(app, KM_WORKSPACE_PREV)) ui_cycle_workspace(app, -1);
    if (input_action(app, KM_AREA_MAXIMIZE)) ui_toggle_maximize_area(app);
    if (input_action(app, KM_RENAME) && app->view.modal == MODAL_NONE && app_rename_target(app, &app->rename))
        app->open_rename = true;
    if (input_action(app, KM_HELP)) { // the manual at the page of the editor (and mode) under the mouse
        const Object* mo = app_mode_object(app);
        char node_page[96];
        const char* hovered_node = ui_docs_hovered_node(); // over a node of a node editor: its entry in the reference
        if (hovered_node) snprintf(node_page, sizeof node_page, "node:%s", hovered_node);
        if (hovered_node) app_manual_open(app, node_page);
        else app_manual_open(app, docs_topic_for_editor(app->hover_editor, app->mode,
                                                mo && mo->type == OBJ_ARMATURE ? DOCS_OB_ARMATURE
                                                : (mo && mo->type == OBJ_CURVE ? DOCS_OB_CURVE : DOCS_OB_OTHER)));
    }
    if (input_action(app, KM_QUICK_FAVORITES)) ui_favorites_open(app);
    if (input_action(app, KM_ANIM_PIE)) { // the animator's pie: the 3D view (Object / Pose Mode) and the animation editors
        int ed = app->hover_editor;
        bool there = ed == ED_VIEW3D ? (app->mode == MODE_POSE || app->mode == MODE_OBJECT)
                                     : (ed == ED_TIMELINE || ed == ED_ANIM_TIMELINE || ed == ED_DOPESHEET || ed == ED_GRAPH ||
                                        ed == ED_NLA || ed == ED_POSELIB || ed == ED_PICKER);
        if (there) ui_anim_pie_open(app, io->MousePos.x, io->MousePos.y);
    }
    if (input_action(app, KM_SEARCH_MENU)) ui_search_menu_open(app);
    // Shift+F-keys: the area under the mouse becomes that editor (some keys cycle two editors), as in Blender.
    static const int area_keys[][2] = { { KM_AREA_TYPE_VIEW3D, ED_VIEW3D },       { KM_AREA_TYPE_SHADER, ED_SHADER },
                                        { KM_AREA_TYPE_GRAPH, ED_GRAPH },         { KM_AREA_TYPE_PROPERTIES, ED_PROPERTIES },
                                        { KM_AREA_TYPE_OUTLINER, ED_OUTLINER },   { KM_AREA_TYPE_IMAGE, ED_IMAGE },
                                        { KM_AREA_TYPE_DOPESHEET, ED_DOPESHEET }, { KM_AREA_TYPE_ASSETS, ED_ASSETS },
                                        { KM_AREA_TYPE_SEQUENCER, ED_SEQUENCER }, { KM_AREA_TYPE_CLIP, ED_CLIP } };
    for (size_t k = 0; k < sizeof area_keys / sizeof area_keys[0]; k++)
        if (input_action(app, area_keys[k][0])) ui_area_set_editor_under_mouse(app, area_keys[k][1]);

    // Timeline (Blender keymap): Space play/pause, arrows step, Shift+arrows ends, Up/Down keyframes.
    if (input_action(app, KM_PLAY)) app_toggle_play(app);
    if (input_action(app, KM_FRAME_PREV)) app_set_frame(app, s->frame_current - 1);
    if (input_action(app, KM_FRAME_NEXT)) app_set_frame(app, s->frame_current + 1);
    if (input_action(app, KM_FRAME_START)) app_set_frame(app, s->frame_start);
    if (input_action(app, KM_FRAME_END)) app_set_frame(app, s->frame_end);
    if (input_action(app, KM_KEY_NEXT)) app_jump_key(app, 1);
    if (input_action(app, KM_KEY_PREV)) app_jump_key(app, -1);
    if (app->timeline_hovered) {
        AnimFilter f = app_anim_filter(app);
        if (input_action(app, KM_TL_DELETE_KEYS)) app_delete_selected_keys(app);
        if (input_action(app, KM_TL_SELECT_ALL)) anim_keys_select_all(s, &f, 0), gp_anim_select_all(s, &f, 0);
        if (input_action(app, KM_TL_DESELECT_ALL)) anim_keys_select_all(s, &f, 1), gp_anim_select_all(s, &f, 1);
        if (app->mode == MODE_PAINT_GPENCIL || app->mode == MODE_EDIT_GPENCIL) { // the drawing's keys, not the object's
            if (input_action(app, KM_GP_BLANK_FRAME)) app_gpencil_blank_frame(app);
            else if (input_action(app, KM_TL_INSERT_KEY)) app_gpencil_menu(app, GP_MENU_KEYS);
        } else if (input_action(app, KM_TL_INSERT_KEY)) {
            app_insert_keyframe(app);
        }
        if (input_action(app, KM_TL_DELETE_KEY)) app_delete_keyframe(app);
        if (input_action(app, KM_TL_MARKER_ADD)) app_marker_add(app);
        // the Animation Timeline's tools (app_animtl.c), on both timelines
        if (input_action(app, KM_ATL_NUDGE_LEFT)) app_animtl_nudge(app, -1.0f);
        if (input_action(app, KM_ATL_NUDGE_RIGHT)) app_animtl_nudge(app, 1.0f);
        if (input_action(app, KM_ATL_INBETWEEN_ADD)) app_animtl_inbetween(app, 1);
        if (input_action(app, KM_ATL_INBETWEEN_REMOVE)) app_animtl_inbetween(app, -1);
        if (input_action(app, KM_ATL_SMART_KEY)) app_animtl_smart_key(app);
    }
    if (input_action(app, KM_UNDO)) app_undo(app);
    if (input_action(app, KM_REDO)) app_redo(app);
    if (input_action(app, KM_FILE_SAVE)) app_save(app, false);
    if (input_action(app, KM_FILE_SAVE_AS)) app_save(app, true);
    if (input_action(app, KM_FILE_SAVE_INCREMENT)) app_save_incremental(app);
    if (input_action(app, KM_FILE_OPEN)) app_request(app, PENDING_OPEN);
    if (input_action(app, KM_FILE_LINK)) app_pipeline_link_dialog(app, false);
    if (input_action(app, KM_FILE_APPEND)) app_pipeline_link_dialog(app, true);
    if (input_action(app, KM_FILE_NEW)) app_request(app, PENDING_NEW);
    if (input_action(app, KM_QUIT)) app_request(app, PENDING_QUIT);
}

// Repeated clicks on the same spot (within a few pixels) cycle through what lies under the mouse, as in Blender:
// the first click takes the front object (or bone), the next one the one behind it, and so on.
static float s_cycle_x = -1e9f, s_cycle_y = -1e9f;

static bool same_click_spot(const App* app, float mx, float my) {
    float r = 4.0f * app->ui_scale;
    return fabsf(mx - s_cycle_x) <= r && fabsf(my - s_cycle_y) <= r;
}

// The candidate after the current one in a pick list, or -1 when current isn't in it.
static int cycle_next(const int* list, int n, int current) {
    for (int k = 0; k < n; k++)
        if (list[k] == current) return (k + 1) % n;
    return -1;
}

// The clicked mesh element becomes the active one (Active Element pivot, Normal orientation).
static void set_edit_active(App* app, int hit) {
    static const int kinds[3] = { XF_ACTIVE_VERT, XF_ACTIVE_EDGE, XF_ACTIVE_FACE };
    app->edit_active_kind = hit < 0 ? XF_ACTIVE_NONE : kinds[app->select_mode];
    app->edit_active = hit < 0 ? 0 : (uint32_t)hit;
}

// Multi-object Edit Mode: the object with the element nearest to the mouse becomes the active one (the click works on
// it); a click that replaces the selection clears the other objects' selections. Returns the object under the mouse.
static int edit_click_focus(App* app, float mx, float my, bool clear_others) {
    if (!app_edit_multi(app)) return app->edit_object;
    int obj = app_edit_object_at(app, mx, my);
    if (clear_others) {
        Scene* s = &app->scene;
        for (int k = 0; k < app->edit_count; k++) {
            int i = app->edit_objects[k];
            if (i == obj) continue;
            Object* o = &s->objects[i];
            if (o->type == OBJ_MESH && o->mesh >= 0) {
                mesh_select_all(&s->meshes[o->mesh], false);
                s->meshes[o->mesh].overlay_dirty = true;
            } else if (object_curve(s, o)) {
                curve_select_all(object_curve(s, o), 1);
            } else if (object_armature(s, o)) {
                Armature* a = object_armature(s, o);
                for (int b = 0; b < a->bone_count; b++) a->bones[b].select = a->bones[b].select_head = a->bones[b].select_tail = false;
            }
        }
    }
    if (obj >= 0) app_edit_set_active(app, obj);
    return obj;
}

static void click_select(App* app, float mx, float my, bool extend) {
    bool again = same_click_spot(app, mx, my) && !extend;
    s_cycle_x = mx;
    s_cycle_y = my;
    if (app->mode == MODE_EDIT_GPENCIL) { // whole strokes (Shift toggles; nothing hit deselects all)
        app_gpencil_edit_click(app, mx, my, extend);
        return;
    }
    if (app->mode == MODE_EDIT) edit_click_focus(app, mx, my, !extend);
    Mesh* m = app_edit_mesh(app);
    if (m) {
        const Object* eo = &app->scene.objects[app->edit_object];
        int hit = edit_pick(&app->view, eo, m, app->select_mode, mx, my);
        edit_click_select(&app->view, eo, m, app->select_mode, mx, my, extend);
        set_edit_active(app, hit);
        app_merge_select_history(app, hit, extend); // At First / At Last
        return;
    }
    if (app_curve_click(app, mx, my, extend)) return;
    Armature* ea = app_edit_armature(app);
    Armature* pa = ea ? ea : app_pose_armature(app);
    uint64_t sel0 = pa ? bone_selection_key(pa) : 0; // a click that changes the bones' selection is an undo step
    // Mesh picking: a click on a region of the mesh selects its control (a visible bone there still wins).
    if (pa && !ea && app_mesh_pick_click(app, mx, my, extend, again)) {
        if (bone_selection_key(pa) != sel0) undo_push(app, N_("Selecionar"));
        return;
    }
    if (pa) {
        const Object* o = &app->scene.objects[app->edit_object];
        int bones[32], parts[32];
        int n = bone_pick_all(&app->scene, &app->view, o, pa, ea != NULL, mx, my, 10.0f * app->ui_scale, bones, parts, 32);
        int k = n > 0 ? 0 : -1;
        if (again && n > 1 && pa->active >= 0 && pa->active < pa->bone_count && pa->bones[pa->active].select) {
            int next = cycle_next(bones, n, pa->active);
            if (next >= 0) k = next;
        }
        bone_select_hit(pa, k >= 0 ? bones[k] : -1, k >= 0 ? parts[k] : 0, ea != NULL, extend);
        if (bone_selection_key(pa) != sel0) undo_push(app, N_("Selecionar"));
        return;
    }
    if (app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT || app->mode == MODE_PAINT_GPENCIL) return;
    int hit = view3d_pick(&app->view, &app->scene, mx, my);
    const Scene* s = &app->scene;
    if (again && hit >= 0 && s->active >= 0 && s->active < s->object_count && s->objects[s->active].selected) {
        int list[64];
        int n = view3d_pick_all(&app->view, s, mx, my, 12.0f, list, 64);
        int next = n > 1 ? cycle_next(list, n, s->active) : -1;
        if (next >= 0) hit = list[next];
    }
    const View3D* v = &app->view;
    if (hit < 0 && v->camera_view) { // looking through the camera: its frame's border selects it, as in Blender
        float cx = v->frame_cx, cy = v->frame_cy, hw = v->frame_w * 0.5f, hh = v->frame_h * 0.5f;
        float dx = fabsf(mx - cx) - hw, dy = fabsf(my - cy) - hh, tol = 6.0f * app->ui_scale;
        bool on_border = (fabsf(dx) <= tol && dy <= tol) || (fabsf(dy) <= tol && dx <= tol);
        int cam = render_find_camera(&app->scene);
        if (on_border && cam >= 0) hit = cam;
    }
    if (extend && hit < 0) return;
    app_set_object_selection(app, hit, extend);
    // The profile's behavior (Maya poses joints with no mode): a click on an armature goes on to its bone
    if (app->pose_direct && !extend && app->mode == MODE_OBJECT && hit >= 0 && app->scene.objects[hit].type == OBJ_ARMATURE) {
        app_toggle_pose_mode(app);
        if (app->mode == MODE_POSE && app_pose_armature(app)) click_select(app, mx, my, false);
    }
}

static void box_select_one(App* app, float x1, float y1, ImGuiIO* io);

// Edit Mode of a mesh: Alt+click selects the edge loop under the mouse (Shift+Alt toggles it, Ctrl+Alt: the edge ring;
// Blender's mesh.loop_select / mesh.edgering_select). With Emulate 3 Button Mouse, Alt+click navigates instead.
static bool loop_click(App* app, float x, float y, ImGuiIO* io) {
    if (!io->KeyAlt || app->prefs.emulate_3button || app->prefs.nav_style != NAV_STYLE_BLENDER || !app_edit_mesh(app)) return false;
    app_loop_select_click(app, x, y, io->KeyCtrl, io->KeyShift ? LOOPSEL_TOGGLE : LOOPSEL_SET);
    return true; // on empty space nothing changes
}

static void box_select(App* app, float x1, float y1, ImGuiIO* io) {
    if (app->mode == MODE_EDIT) { // every object in Edit Mode (its own Set / Add / Subtract)
        EDIT_EACH(app, false) box_select_one(app, x1, y1, io);
        return;
    }
    box_select_one(app, x1, y1, io);
}

// What the modifiers do in a region selection, by the interface profile's mouse map (Maya: Shift toggles)
static SelectOp region_select_op(App* app, ImGuiIO* io) {
    static MouseMap map;
    static int preset = -2;
    if (preset != app->prefs.ui_preset) {
        preset = app->prefs.ui_preset;
        interface_preset_mouse(preset, &map);
    }
    return (SelectOp)mouse_select_op(map.select_style, io->KeyShift, io->KeyCtrl);
}

static void box_select_one(App* app, float x1, float y1, ImGuiIO* io) {
    SelectOp op = region_select_op(app, io);
    if (app->mode == MODE_EDIT_GPENCIL) { // GpSelOp has SelectOp's order; the touch bar's Shift counts too
        if (op == SELOP_SET && (ui_touchbar_mods() & 1 /* GLFW_MOD_SHIFT */)) op = SELOP_ADD;
        app_gpencil_edit_box(app, app->box_x0, app->box_y0, x1, y1, (int)op);
        return;
    }
    Mesh* m = app_edit_mesh(app);
    Armature* ea = app_edit_armature(app);
    Armature* pa = ea ? ea : app_pose_armature(app);
    if (m && op == SELOP_SET) app_merge_history_clear(app);
    if (m)
        edit_box_select(&app->view, &app->scene.objects[app->edit_object], m, app->select_mode, app->box_x0, app->box_y0,
                        x1, y1, op);
    else if (app_edit_curve(app))
        app_curve_box(app, app->box_x0, app->box_y0, x1, y1, op == SELOP_TOGGLE ? (int)SELOP_ADD : (int)op);
    else if (pa) {
        uint64_t sel0 = bone_selection_key(pa);
        bone_box_select(&app->view, &app->scene.objects[app->edit_object], pa, ea != NULL, app->box_x0, app->box_y0, x1,
                        y1, op);
        if (bone_selection_key(pa) != sel0) undo_push(app, N_("Selecionar"));
    } else if (app->mode == MODE_OBJECT)
        object_box_select(&app->view, &app->scene, app->box_x0, app->box_y0, x1, y1, op);
}

// C: the circle selection (Blender's view3d.select_circle). Left drag paints the selection, Shift+left or the middle
// button erases it, the wheel or +/- resize the circle, right click, Esc or Enter end it. Meshes (every object in Edit
// Mode), bones (Pose and Edit Mode) and objects; a stroke that changes the bones is one undo step, as the box.
float input_circle_radius(const App* app) { return (app->circle_r > 0.0f ? app->circle_r : 25.0f) * app->ui_scale; }

static void circle_select_paint(App* app, float mx, float my, SelectOp op) {
    float r = input_circle_radius(app);
    if (app->mode == MODE_EDIT && app_edit_mesh(app)) {
        EDIT_EACH(app, false) {
            Mesh* m = app_edit_mesh(app);
            if (m) edit_circle_select(&app->view, &app->scene.objects[app->edit_object], m, app->select_mode, mx, my, r, op);
        }
        return;
    }
    Armature* ea = app_edit_armature(app);
    Armature* pa = ea ? ea : app_pose_armature(app);
    if (pa) bone_circle_select(&app->view, &app->scene.objects[app->edit_object], pa, ea != NULL, mx, my, r, op);
    else if (app->mode == MODE_OBJECT) object_circle_select(&app->view, &app->scene, mx, my, r, op);
}

void input_box_begin(App* app) {
    app->box_modal = true;
    app->lasso_modal = false;
    app->circle_on = false;
    app_set_status(app, "%s", TR("Caixa: arraste para selecionar (Shift soma, Ctrl tira); botão direito ou Esc cancela"));
}

void input_lasso_begin(App* app) {
    if (!app->lasso_pts) app->lasso_pts = malloc(APP_LASSO_MAX * sizeof *app->lasso_pts);
    if (!app->lasso_pts) return;
    app->lasso_modal = true;
    app->box_modal = false;
    app->circle_on = false;
    app->lasso_n = 0;
    app_set_status(app, "%s", TR("Laço: arraste em volta para selecionar (Shift soma, Ctrl tira); botão direito ou Esc cancela"));
}

static void lasso_select(App* app, SelectOp op) {
    const float (*pts)[2] = (const float (*)[2])app->lasso_pts;
    int n = app->lasso_n;
    if (n < 3) return;
    if (app->mode == MODE_EDIT && app_edit_mesh(app)) {
        EDIT_EACH(app, false) {
            Mesh* m = app_edit_mesh(app);
            if (m && op == SELOP_SET) app_merge_history_clear(app);
            if (m) edit_lasso_select(&app->view, &app->scene.objects[app->edit_object], m, app->select_mode, pts, n, op);
        }
        return;
    }
    Armature* ea = app_edit_armature(app);
    Armature* pa = ea ? ea : app_pose_armature(app);
    if (pa) {
        uint64_t sel0 = bone_selection_key(pa);
        bone_lasso_select(&app->view, &app->scene.objects[app->edit_object], pa, ea != NULL, pts, n, op);
        if (bone_selection_key(pa) != sel0) undo_push(app, N_("Selecionar"));
    } else if (app->mode == MODE_OBJECT) {
        object_lasso_select(&app->view, &app->scene, pts, n, op);
    }
}

// The modal box (B) and lasso: true while they own the mouse.
static bool region_modal_update(App* app, float mx, float my, ImGuiIO* io, bool hover) {
    if (!app->box_modal && !app->lasso_modal) return false;
    bool down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
    if (!app->lmb_pending) { // waiting for the drag
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) {
            app->box_modal = app->lasso_modal = false;
            return true;
        }
        if (hover && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
            app->lmb_pending = true;
            app->box_x0 = mx;
            app->box_y0 = my;
            app->box_active = app->box_modal;
            app->lasso_n = 0;
            if (app->mode == MODE_EDIT_GPENCIL) app_gpencil_edit_press(app);
        }
        return true;
    }
    if (app->lasso_modal && down && app->lasso_n < APP_LASSO_MAX) { // a point every few pixels
        float* last = app->lasso_n ? app->lasso_pts[app->lasso_n - 1] : NULL;
        float dx = last ? mx - last[0] : 4.0f, dy = last ? my - last[1] : 4.0f;
        if (dx * dx + dy * dy >= 9.0f) {
            app->lasso_pts[app->lasso_n][0] = mx;
            app->lasso_pts[app->lasso_n][1] = my;
            app->lasso_n++;
        }
    }
    if (!down) { // released: select and leave the tool
        if (app->mode == MODE_EDIT_GPENCIL && !app_gpencil_edit_contact_end(app)) app->lmb_pending = false; // two fingers
        else if (app->box_modal) box_select(app, mx, my, io);
        else lasso_select(app, region_select_op(app, io));
        app->lmb_pending = false;
        app->box_active = false;
        app->box_modal = app->lasso_modal = false;
        app->lasso_n = 0;
    }
    return true;
}

// Ctrl + right drag: the lasso, as in Blender's keymap (it adds to the selection; with Shift it takes away). The
// button goes down as a click that waits (s_rlasso 1); once the mouse moves a few pixels it is the lasso (2). Let go
// without moving and it is the Ctrl + right click of before (Extrude to Cursor in a mesh, the context menu elsewhere).
static int s_rlasso;
static float s_rlasso_x, s_rlasso_y;

static bool rmb_lasso_wanted(App* app) {
    if (app->mode == MODE_EDIT) return app_edit_mesh(app) != NULL || app_edit_armature(app) != NULL;
    return app->mode == MODE_OBJECT || app_pose_armature(app) != NULL;
}

static void rmb_lasso_begin(float mx, float my) {
    s_rlasso = 1;
    s_rlasso_x = mx;
    s_rlasso_y = my;
}

static void rmb_lasso_point(App* app, float mx, float my) {
    if (app->lasso_n >= APP_LASSO_MAX) return;
    app->lasso_pts[app->lasso_n][0] = mx;
    app->lasso_pts[app->lasso_n][1] = my;
    app->lasso_n++;
}

static bool rmb_lasso_update(App* app, float mx, float my, ImGuiIO* io) {
    if (!s_rlasso) return false;
    bool down = igIsMouseDown_Nil(ImGuiMouseButton_Right);
    if (input_action(app, KM_MODAL_CANCEL)) { // Esc gives up
        s_rlasso = 0;
        app->lasso_rmb = false;
        app->lasso_n = 0;
        return true;
    }
    if (s_rlasso == 1) {
        float dx = mx - s_rlasso_x, dy = my - s_rlasso_y;
        if (!down) { // a click
            s_rlasso = 0;
            if (app_edit_mesh(app)) app_mtool_extrude_to_cursor(app, s_rlasso_x, s_rlasso_y);
            else app->open_context_menu = true;
        } else if (dx * dx + dy * dy >= 16.0f) {
            if (!app->lasso_pts) app->lasso_pts = malloc(APP_LASSO_MAX * sizeof *app->lasso_pts);
            if (!app->lasso_pts) {
                s_rlasso = 0;
                return true;
            }
            s_rlasso = 2;
            app->lasso_rmb = true;
            app->box_modal = app->lasso_modal = false;
            app->lasso_n = 0;
            rmb_lasso_point(app, s_rlasso_x, s_rlasso_y);
            rmb_lasso_point(app, mx, my);
        }
        return true;
    }
    if (down) { // a point every few pixels
        const float* last = app->lasso_pts[app->lasso_n - 1];
        float dx = mx - last[0], dy = my - last[1];
        if (dx * dx + dy * dy >= 9.0f) rmb_lasso_point(app, mx, my);
    } else {
        lasso_select(app, io->KeyShift ? SELOP_SUB : SELOP_ADD);
        s_rlasso = 0;
        app->lasso_rmb = false;
        app->lasso_n = 0;
    }
    return true;
}

void input_circle_begin(App* app) {
    if (app->circle_r <= 0.0f) app->circle_r = 25.0f; // Blender's default radius
    app->box_modal = app->lasso_modal = false;
    app->circle_on = true;
    app->circle_stroke = 0;
}

static void circle_select_update(App* app, float mx, float my, ImGuiIO* io, bool hover) {
    float* r = &app->circle_r;
    float step = *r * 0.1f > 1.0f ? *r * 0.1f : 1.0f;
    if (hover && io->MouseWheel != 0.0f) *r -= io->MouseWheel * step; // wheel up shrinks, as in Blender
    if (igIsKeyPressed_Bool(ImGuiKey_KeypadAdd, true) || igIsKeyPressed_Bool(ImGuiKey_Equal, true)) *r += step;
    if (igIsKeyPressed_Bool(ImGuiKey_KeypadSubtract, true) || igIsKeyPressed_Bool(ImGuiKey_Minus, true)) *r -= step;
    *r = clampf(*r, 2.0f, 500.0f);
    Armature* ea = app_edit_armature(app);
    Armature* pa = ea ? ea : app_pose_armature(app);
    bool left = igIsMouseDown_Nil(ImGuiMouseButton_Left), middle = igIsMouseDown_Nil(ImGuiMouseButton_Middle);
    if (!app->circle_stroke && hover && (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) ||
                                         igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false))) {
        app->circle_stroke = (middle || io->KeyShift) ? 2 : 1;
        app->circle_bones0 = pa ? bone_selection_key(pa) : 0;
    }
    if (app->circle_stroke) {
        if (left || middle) circle_select_paint(app, mx, my, app->circle_stroke == 2 ? SELOP_SUB : SELOP_ADD);
        else {
            if (pa && bone_selection_key(pa) != app->circle_bones0) undo_push(app, N_("Selecionar"));
            app->circle_stroke = 0;
        }
    }
    if (!app->circle_stroke && (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL) ||
                                input_action(app, KM_MODAL_CONFIRM) || igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false)))
        app->circle_on = false;
}

// Move/Rotate/Scale tools: dragging from an element (or object) selects it if needed and transforms the
// selection; dragging from empty space draws a selection box, like Blender's tweak tools.
static bool tool_drag_begin(App* app) {
    if (app->mode == MODE_EDIT_GPENCIL) return false; // a drag is always the box (G / R / S are keys and menu items)
    static const ModalMode modes[TOOL_COUNT] = { MODAL_NONE, MODAL_GRAB, MODAL_ROTATE, MODAL_SCALE, MODAL_GRAB };
    static const char* labels[TOOL_COUNT] = { "", N_("Mover"), N_("Rotacionar"), N_("Escalar"), N_("Mover") };
    if (app_mtool_drag(app, app->box_x0, app->box_y0)) return true; // the drag tools of Edit Mode (To Sphere, Bisect...)
    if (app_mesh_tool_active(app)) return false;               // a gizmo tool: dragging off it draws a box
    if (app->tool <= TOOL_SELECT || app->tool >= TOOL_COUNT) return false;
    float x = app->box_x0, y = app->box_y0;
    Mesh* m = app_edit_mesh(app);
    Armature* ea = app_edit_armature(app);
    Armature* pa = ea ? ea : app_pose_armature(app);
    int ctrl = -1;
    int under = app_edit_multi(app) ? app_edit_object_at(app, x, y) : -1;
    if (under >= 0) { // the object under the mouse takes the drag
        app_edit_set_active(app, under);
        m = app_edit_mesh(app);
        ea = app_edit_armature(app);
        pa = ea ? ea : app_pose_armature(app);
    }
    if (m) {
        const Object* o = &app->scene.objects[app->edit_object];
        int hit = edit_pick(&app->view, o, m, app->select_mode, x, y);
        if (hit < 0) return false;
        bool selected = app->select_mode == SELECT_VERTEX ? m->vsel[hit]
                        : app->select_mode == SELECT_EDGE ? mesh_edge_selected(m, (uint32_t)hit)
                                                          : mesh_face_selected(m, (uint32_t)hit);
        if (!selected) {
            edit_click_focus(app, x, y, true); // the other objects' selections go too
            edit_click_select(&app->view, o, m, app->select_mode, x, y, false);
            set_edit_active(app, hit);
        }
    } else if (app_edit_curve(app)) {
        if (!app_curve_tool_pick(app, x, y)) return false;
    } else if (pa && !ea && (ctrl = app_mesh_pick_bone_at(app, x, y)) >= 0) { // dragging a mesh region moves its control
        if (!pa->bones[ctrl].select) app_mesh_pick_click(app, x, y, false, false);
    } else if (pa) {
        const Object* o = &app->scene.objects[app->edit_object];
        int part = 0;
        int hit = bone_pick(&app->scene, &app->view, o, pa, ea != NULL, x, y, 10.0f * app->ui_scale, &part);
        if (hit < 0) return false;
        const Bone* b = &pa->bones[hit];
        bool selected = !ea || part == 0 ? b->select : (part == 1 ? b->select_head : b->select_tail);
        if (!selected) bone_click_select(&app->scene, &app->view, o, pa, ea != NULL, x, y, false, 10.0f * app->ui_scale);
    } else if (app->mode == MODE_OBJECT) {
        int hit = view3d_pick(&app->view, &app->scene, x, y);
        if (hit < 0) return false;
        if (!app->scene.objects[hit].selected) app_set_object_selection(app, hit, false);
    } else {
        return false;
    }
    app_transform_begin(app, modes[app->tool], labels[app->tool]);
    s_tool_drag = app->view.modal != MODAL_NONE;
    s_manip_moved = true;
    return s_tool_drag;
}

static void start_nav(App* app, int button, NavMode mode) {
    s_nav_button = button;
    app->view.nav = mode;
    s_nav_pivot_ok = mode == NAV_ORBIT && app->prefs.orbit_selection && app_selection_center(app, &s_nav_pivot);
}

static float zoom_sign(const App* app) { return app->prefs.invert_zoom ? -1.0f : 1.0f; }

// Walk navigation (Blender's Walk, Shift+`): the mouse turns the head (the cursor is captured, so it never hits the
// screen's edge), W/A/S/D move, E or Space go up and Q down, Shift runs and Alt creeps, the wheel sets the speed.
// A click or Enter keeps the view, a right click or Esc goes back to where it started. Looking through the camera,
// the walk flies the camera object itself (one undo step and an autokey at the end; Esc puts it back).
static void walk_begin(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    app->walking = true;
    app->walk_saved = app->view;
    app->walk_camera = app->view.camera_view ? render_find_camera(&app->scene) : -1;
    if (app->walk_camera >= 0) {
        const Object* cam = &app->scene.objects[app->walk_camera];
        app->walk_cam_loc = cam->loc;
        app->walk_cam_rot = cam->rot;
        app->walk_cam_scale = cam->scale;
    } else {
        view3d_leave_camera(&app->view);
    }
    if (app->view.ortho) {
        app->view.ortho = false;
        app->view.auto_ortho = false;
    }
    if (!g_platform_synthetic_input) glfwSetInputMode(app->window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
}

static void walk_end(App* app, bool keep) {
    app->walking = false;
    int ci = app->walk_camera;
    app->walk_camera = -1;
    if (ci >= 0 && ci < app->scene.object_count) {
        Object* cam = &app->scene.objects[ci];
        if (keep) {
            app_autokey(app, ci);
            undo_push(app, N_("Navegação em primeira pessoa"));
        } else {
            cam->loc = app->walk_cam_loc;
            cam->rot = app->walk_cam_rot;
            cam->scale = app->walk_cam_scale;
            scene_update_world(&app->scene);
            app_view_camera(app);
        }
    } else if (!keep) {
        app->view = app->walk_saved;
    }
    glfwSetInputMode(app->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    const View3D* v = &app->view; // the cursor comes back in the middle of the view
    if (!g_platform_synthetic_input) glfwSetCursorPos(app->window, (v->x + v->w * 0.5f), (v->y + v->h * 0.5f));
}

static void walk_update(App* app, ImGuiIO* io) {
    View3D* v = &app->view;
    float look = 0.35f * app->prefs.orbit_sensitivity;
    view3d_look(v, io->MouseDelta.x * look, io->MouseDelta.y * look);
    if (io->MouseWheel != 0.0f) app->walk_speed = clampf(app->walk_speed * powf(1.25f, io->MouseWheel), 0.05f, 500.0f);
    float speed = app->walk_speed * (io->KeyShift ? 4.0f : 1.0f) * (io->KeyAlt ? 0.25f : 1.0f) * io->DeltaTime;
    float f = (igIsKeyDown_Nil(ImGuiKey_W) ? 1.0f : 0.0f) - (igIsKeyDown_Nil(ImGuiKey_S) ? 1.0f : 0.0f);
    float r = (igIsKeyDown_Nil(ImGuiKey_D) ? 1.0f : 0.0f) - (igIsKeyDown_Nil(ImGuiKey_A) ? 1.0f : 0.0f);
    float u = (igIsKeyDown_Nil(ImGuiKey_E) || igIsKeyDown_Nil(ImGuiKey_Space) ? 1.0f : 0.0f) -
              (igIsKeyDown_Nil(ImGuiKey_Q) ? 1.0f : 0.0f);
    if (f != 0.0f || r != 0.0f || u != 0.0f) view3d_walk(v, f * speed, r * speed, u * speed);
    bool cam = app->walk_camera >= 0 && app->walk_camera < app->scene.object_count;
    if (cam) app_camera_place_at_view(app, app->walk_camera); // the camera follows; app_view_camera reads it back
    snprintf(v->header, sizeof v->header,
             cam ? TR("Câmera: W/A/S/D mover   E/Espaço subir   Q descer   Shift correr   "
                      "Roda: velocidade %.2f m/s   Clique: confirmar   Esc: cancelar")
                 : TR("Navegação: W/A/S/D mover   E/Espaço subir   Q descer   Shift correr   "
                      "Roda: velocidade %.2f m/s   Clique: confirmar   Esc: cancelar"),
             app->walk_speed);
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false) ||
        igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false))
        walk_end(app, true);
    else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false))
        walk_end(app, false);
    if (!app->walking) v->header[0] = '\0';
}

// The keys of the typed values during G / R / S (numinput.h): the characters of the frame, Tab, Backspace. In the
// simple mode the letters stay with the transform's keys (X / Y / Z, G / R / S).
static void modal_numinput_keys(View3D* v, ImGuiIO* io) {
    NumInput* n = &v->num;
    for (int i = 0; i < io->InputQueueCharacters.Size; i++) {
        unsigned int c = io->InputQueueCharacters.Data[i];
        if (c == ' ' && !n->expr) continue; // Space confirms
        numinput_char(n, c);
    }
    if (igIsKeyPressed_Bool(ImGuiKey_Backspace, true)) numinput_backspace(n, io->KeyCtrl);
    if (igIsKeyPressed_Bool(ImGuiKey_Tab, false)) numinput_tab(n, io->KeyCtrl || io->KeyShift);
}

// Touch gestures over the 3D viewport (Tlender Mobile, touch screens): two fingers orbit and their pinch zooms toward
// them, three fingers pan (Preferences > Interface > Tamanhos swaps orbit and pan). One finger stays the mouse.
static bool touch_navigate(App* app, View3D* v) {
    int fingers = 0;
    float cx = 0, cy = 0;
    if (!platform_touch_peek(&fingers, &cx, &cy) || !view3d_contains(v, cx, cy)) return false;
    app_gpencil_gesture(app); // a Grease Pencil stroke the first finger began leaves no trace
    float pan_x, pan_y, zoom;
    platform_touch_take(&pan_x, &pan_y, &zoom, &cx, &cy);
    bool orbit = (fingers >= 3) == (app->prefs.touch_two_fingers == 1);
    if (fingers == 2 && zoom > 0.0f && fabsf(zoom - 1.0f) > 1e-4f) {
        float f = 1.0f / zoom; // fingers apart: closer
        if (v->camera_view) view3d_camera_zoom(v, f, cx, cy);
        else view3d_zoom_at(v, f, cx, cy);
    }
    if (pan_x != 0.0f || pan_y != 0.0f) {
        if (orbit) {
            float k = app->prefs.orbit_sensitivity;
            view3d_orbit(v, pan_x * k, pan_y * k);
        } else if (v->camera_view) {
            view3d_camera_pan(v, pan_x, pan_y);
        } else {
            view3d_pan(v, pan_x, pan_y);
        }
    }
    return true;
}

// The gesture nothing took this frame (over the panels, lists and menus): its drag scrolls what is under it, as the
// mouse wheel does. Called after the UI is drawn (the node editors take theirs while drawing).
void input_touch_leftover(App* app) {
    (void)app;
    // A window's zoom reaches its children (lists, the panels' scroll regions), which ImGui scales on their own
    ImGuiContext* g = igGetCurrentContext();
    for (int i = 0; g && i < g->Windows.Size; i++) {
        ImGuiWindow* w = g->Windows.Data[i];
        if (w->RootWindow && w->RootWindow != w) w->FontWindowScale = w->RootWindow->FontWindowScale;
#ifdef TLENDER_MOBILE
        // The floating windows sized for a PC screen (the bug report, the Preferences, the export options...) stay
        // inside the phone's: narrower and moved in, never cut off at the side
        const ImGuiWindowFlags fixed = ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoMove;
        bool menu = (w->Flags & ImGuiWindowFlags_Popup) && !(w->Flags & ImGuiWindowFlags_Modal); // ImGui places them
        if (w->RootWindow == w && w->Active && !(w->Flags & fixed) && !menu) {
            const ImGuiViewport* vp = igGetMainViewport();
            float m = 4.0f, maxw = vp->Size.x - 2.0f * m, maxh = vp->Size.y - 2.0f * m;
            if (w->SizeFull.x > maxw) w->SizeFull.x = w->Size.x = maxw;
            if (w->SizeFull.y > maxh) w->SizeFull.y = w->Size.y = maxh;
            ImVec2 pos = w->Pos;
            pos.x = fminf(fmaxf(pos.x, vp->Pos.x + m), vp->Pos.x + vp->Size.x - m - w->SizeFull.x);
            pos.y = fminf(fmaxf(pos.y, vp->Pos.y + m), vp->Pos.y + vp->Size.y - m - w->SizeFull.y);
            if (pos.x != w->Pos.x || pos.y != w->Pos.y) igSetWindowPos_WindowPtr(w, pos, 0);
        }
#endif
    }
    float pan_x, pan_y, zoom, cx, cy;
    if (!platform_touch_take(&pan_x, &pan_y, &zoom, &cx, &cy)) return;
    // A pinch over a window (an area's panels, the Preferences, the report window...) zooms it: its text and buttons
    // grow or shrink, 50% to 250% (ImGui's Ctrl+wheel window zoom); a floating window grows around the fingers. The
    // 3D view and the node editors took their pinch before this (their own zoom).
    if (zoom > 0.0f && fabsf(zoom - 1.0f) > 1e-4f) {
        ImGuiWindow *hw = NULL, *under = NULL;
        igFindHoveredWindowEx((ImVec2){ cx, cy }, false, &hw, &under);
        if (hw && hw->RootWindow) {
            ImGuiWindow* w = hw->RootWindow;
            float old = w->FontWindowScale > 0.0f ? w->FontWindowScale : 1.0f;
            float ns = fminf(2.5f, fmaxf(0.5f, old * zoom));
            float s = ns / old;
            w->FontWindowScale = ns;
            if (!(w->Flags & ImGuiWindowFlags_NoMove) && !(w->Flags & ImGuiWindowFlags_NoResize)) {
                ImVec2 pos = { w->Pos.x + (1.0f - s) * (cx - w->Pos.x), w->Pos.y + (1.0f - s) * (cy - w->Pos.y) };
                igSetWindowPos_WindowPtr(w, pos, 0);
                w->Size.x = floorf(w->Size.x * s);
                w->Size.y = floorf(w->Size.y * s);
                w->SizeFull.x = floorf(w->SizeFull.x * s);
                w->SizeFull.y = floorf(w->SizeFull.y * s);
            }
        }
    }
    ImGuiIO* io = igGetIO_Nil();
    float font = igGetFontSize();
    if (font <= 0.0f) return;
    float wx = pan_x / (2.0f * font), wy = pan_y / (5.0f * font); // ImGui scrolls 2 and 5 font heights a step
    if (wx != 0.0f || wy != 0.0f) ImGuiIO_AddMouseWheelEvent(io, wx, wy);
}

// The tool before the current one (Maya's Y): followed here every frame, whoever changes app->tool.
static int s_tool_now = -1, s_tool_before = -1;

static void tool_track(App* app) {
    if (app->tool == s_tool_now) return;
    s_tool_before = s_tool_now;
    s_tool_now = app->tool;
}

void input_tool_last(App* app) {
    if (s_tool_before < 0 || s_tool_before >= TOOL_COUNT || s_tool_before == app->tool) return;
    app->tool = s_tool_before; // tool_track swaps the two on the next frame
}

// A chord's key is down now with exactly its modifiers (the held keys and the tap x hold keys).
static bool chord_down(KmChord c) {
    if (!c.key) return false;
    ImGuiIO* io = igGetIO_Nil();
    uint8_t mods = (uint8_t)((io->KeyCtrl ? KM_MOD_CTRL : 0) | (io->KeyShift ? KM_MOD_SHIFT : 0) | (io->KeyAlt ? KM_MOD_ALT : 0));
    return mods == c.mods && igIsKeyDown_Nil((ImGuiKey)c.key);
}

// Keys of the interface profile that are not a press: a key held as a modifier (Maya's X / V / C: snapping to the grid,
// to vertices or to edges while it is down; the scene's snapping comes back when it is released) and a key that does
// one thing on a tap and another when held (Maya's Space).
static void profile_keys(App* app, bool keys_ok) {
    static const struct {
        int action;
        uint8_t element;
    } HOLDS[] = { { KM_HOLD_SNAP_GRID, SNAP_INCREMENT }, { KM_HOLD_SNAP_VERTEX, SNAP_VERTEX }, { KM_HOLD_SNAP_EDGE, SNAP_EDGE } };
    static int held = -1; // the action whose key is down
    static bool was_on;
    static uint8_t was_elements;
    int now = -1;
    for (int i = 0; keys_ok && i < 3 && now < 0; i++)
        for (int s = 0; s < KM_SLOTS; s++)
            if (chord_down(app->prefs.keymap.chord[HOLDS[i].action][s])) now = i;
    if (now != held) {
        SnapSettings* snap = &app->scene.snap;
        if (held < 0) { // the scene's own snapping, to give back
            was_on = snap->on;
            was_elements = snap->elements;
        }
        if (now >= 0) {
            snap->on = true;
            snap->elements = HOLDS[now].element;
        } else {
            snap->on = was_on;
            snap->elements = was_elements;
        }
        held = now;
    }

    // Maya's D held: the pivot (the origin) is what moves while the key is down
    static bool origins_held, origins_was;
    bool d_down = false;
    for (int s = 0; keys_ok && s < KM_SLOTS; s++) d_down = d_down || chord_down(app->prefs.keymap.chord[KM_HOLD_AFFECT_ORIGINS][s]);
    if (d_down != origins_held && app->view.modal == MODAL_NONE) { // never in the middle of a transform
        if (d_down) origins_was = app->affect_origins;
        app_object_affect_origins(app, d_down ? true : origins_was);
        origins_held = d_down;
    }

    static KmTapHold taps[UI_PROFILE_TAPS];
    static int tap_count, tap_preset = -2;
    if (tap_preset != app->prefs.ui_preset) {
        tap_preset = app->prefs.ui_preset;
        tap_count = interface_preset_tap_holds(tap_preset, taps, UI_PROFILE_TAPS);
    }
    for (int i = 0; i < tap_count; i++) {
        int action = km_tap_hold_step(&taps[i], keys_ok && chord_down(taps[i].chord), igGetTime());
        if (action == KM_TAP_HOTBOX) { // MI18: held, the profile's Hotbox opens until the key is let go
            ui_hotbox_open(app, taps[i].chord.key);
            continue;
        }
        if (action < 0) continue;
        app->inject_action = action;
        app->inject_age = 0;
        app->inject_editor = app->hover_editor;
    }
}

void input_handle(App* app) {
    ImGuiIO* io = igGetIO_Nil();
    View3D* v = &app->view;
    Scene* s = &app->scene;
    const Prefs* p = &app->prefs;
    float mx = io->MousePos.x, my = io->MousePos.y;
    if (v->nav == NAV_NONE && !app->corner_drag) touch_navigate(app, v);
    bool hover = view3d_contains(v, mx, my) && app_view_mouse_free(app);
    bool keys_ok = !io->WantTextInput && !app->keymap_capturing && !ui_menu_open();
    tool_track(app);
    app_view_history_track(app);
    dead_keys_track(keys_ok);
    profile_keys(app, keys_ok);
    // An action picked in Quick Favorites or F3 goes to the editor it was picked over, even if the menu left the
    // mouse elsewhere; unused for a few frames, it lapses.
    ui_action_feed(app); // the next of the actions a script or the AI called by name
    if (app->inject_action >= 0) {
        if (app->inject_age++ > 3) app->inject_action = -1;
        else if (app->inject_editor == ED_VIEW3D && !app->corner_drag) hover = keys_ok = true;
    }
    if (app->corner_drag) hover = false; // the area corner owns the mouse
    // A modal that follows the mouse (G / R / S and the gizmos, the pose sliders, the curve tilt, F / Shift+F, the
    // sculpt and texture paint modals, the hard surface tools, Merge by Distance): Shift slows it down (ui_input.c).
    {
        int sp = app->sculpt ? app->sculpt->phase : SCP_NONE;
        int tp = app->texpaint ? app->texpaint->phase : TPP_NONE;
        bool follows = v->modal != MODAL_NONE || app->pose_slider || app->curve_modal || app->bbone_size_modal ||
                       app->brush_modal || app_hs_modal_active(app) || app_merge_modal_running(app) || sp >= SCP_RADIUS ||
                       tp == TPP_SIZE || tp == TPP_FLOW || tp == TPP_STENCIL;
        // touch: a finger moves the cursor of a key-started modal like a touchpad and lifting confirms (a gizmo drag
        // already holds the finger down, so it stays a drag)
        platform_touch_hover_mode(follows);
        if (follows || app->obj_gizmo_drag) {
            ui_precision_modal();
            ui_wrap_request(v->x, v->y, v->x + v->w, v->y + v->h); // the cursor comes back from the other side
        }
        if (v->nav != NAV_NONE) ui_wrap_request(v->x, v->y, v->x + v->w, v->y + v->h); // orbit, pan, zoom drags too
    }

    app_retopo_tick(app); // the automatic retopology finished in the background
    if (app->walk_request) { // View > Walk Navigation
        app->walk_request = false;
        walk_begin(app);
    }
    if (app->pie_open || app->obj_gizmo_drag) return; // the shading pie and a gizmo drag own the mouse (ui_overlays.c)
    if (ui_marking_menu_active()) return;             // and so does a marking menu (ui_marking_menu.c)
    if (app->walking) { // walk navigation owns the mouse and keyboard
        walk_update(app, io);
        return;
    }
    // AN-D (ui_anim_visual.c): the 2D drawing tool owns the left button in the view while it is on; a keyed point of
    // the arc tracker being dragged; the click that picks the arc tracker's vertex
    if (ui_av_draw_input(app, mx, my, hover)) return;
    if (ui_av_arc_dragging()) {
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) ui_av_arc_drag_end(app, false);
        else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) ui_av_arc_drag_end(app, true);
        else ui_av_arc_drag_update(app, mx, my);
        return;
    }
    // A motion path point being dragged (app_trail.c): the mouse moves it, releasing the button confirms, right click
    // or Esc puts the keys back.
    if (app_trail_dragging(app)) {
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) app_trail_drag_end(app, false);
        else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) app_trail_drag_end(app, true);
        else app_trail_drag_update(app, mx, my);
        return;
    }
    // The tools of the editable path (ui_trail_tools.c, plan item AM9): the smoothing brush and the time handle
    if (ui_trailtools_stroking()) {
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) ui_trailtools_brush_end(app);
        else ui_trailtools_brush_update(app, mx, my);
        return;
    }
    if (ui_trailtools_retiming()) {
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) ui_trailtools_retime_end(app, false);
        else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) ui_trailtools_retime_end(app, true);
        else ui_trailtools_retime_update(app, mx);
        return;
    }
    // The velocity brush (app_simbrush.c, S29): its stroke follows the mouse, releasing the button makes the force,
    // right click or Esc drops it.
    if (app_simbrush_painting()) {
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) app_simbrush_end(app, false);
        else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) app_simbrush_end(app, true);
        else app_simbrush_update(app, mx, my);
        return;
    }
    // Merge by Distance / Merge Meshes (own everything) and Target Weld (its clicks; navigation goes on)
    if (v->modal == MODAL_NONE && app_merge_modal_input(app, mx, my, hover)) return;
    // Camera (app_camera.c): the focus eyedroppers and dragging the focus plane
    if (!app->corner_drag && app_camera_input(app, mx, my, hover, keys_ok)) return;
    // Face markers (app_face.c): the clicks that place the face guides on the mesh
    if (!app->corner_drag && app_face_input(app, mx, my, hover)) return;
    // Destruction (app_destruction.c): the "break here" click on a surface
    if (!app->corner_drag && app_destruction_input(app, mx, my, hover)) return;
    // Pose by dragging (ui_pose_drag.c, optional): the character's handles in Pose Mode; false at once when the tool is off
    if (!app->corner_drag && ui_posedrag_input(app, mx, my, hover, keys_ok)) return;
    // Lighting tools (app_lighting.c): place, aim and orbit the active light
    if (!app->corner_drag && app_lighting_input(app, mx, my, hover, keys_ok)) return;
    // Retopology tools (app_retopo.c): the workspace's brushes and strokes on the target
    if (!app->corner_drag && app_retopo_input(app, mx, my, hover, keys_ok)) return;
    // Hard surface tools (app_hs.c): their modals, G G (slide) and their shortcuts
    if (!app->corner_drag && app_hs_input(app, mx, my, hover, keys_ok)) return;
    // Modal transform in progress: it owns the mouse and keyboard.
    if (v->modal != MODAL_NONE) {
        if (app->xform_release_confirm) { // begun by a tool gizmo drag: releasing the button confirms
            app->xform_release_confirm = false;
            s_tool_drag = true;
            s_manip_moved = true;
        }
        // Typed values (Blender's NumInput): digits, '.', '-' (sign), '/' (inverse), Tab (next value), Backspace;
        // '=' or an operator switch to an expression, where the letters are text (X / Y / Z don't constrain then).
        modal_numinput_keys(v, io);
        if (!numinput_wants_letters(&v->num)) {
            if (input_action(app, KM_MODAL_AXIS_X)) view3d_modal_toggle_axis(v, 0);
            if (input_action(app, KM_MODAL_AXIS_Y)) view3d_modal_toggle_axis(v, 1);
            if (input_action(app, KM_MODAL_AXIS_Z)) view3d_modal_toggle_axis(v, 2);
            if (input_action(app, KM_MODAL_PLANE_X)) view3d_modal_toggle_plane(v, 0);
            if (input_action(app, KM_MODAL_PLANE_Y)) view3d_modal_toggle_plane(v, 1);
            if (input_action(app, KM_MODAL_PLANE_Z)) view3d_modal_toggle_plane(v, 2);
            // As in Blender: G / R / S switch the transform; R again during a rotation turns it into a trackball.
            if (input_action(app, KM_GRAB)) app_transform_switch(app, MODAL_GRAB);
            if (input_action(app, KM_ROTATE)) app_transform_switch(app, MODAL_ROTATE);
            if (input_action(app, KM_SCALE)) app_transform_switch(app, MODAL_SCALE);
        }
        // MR-D: the radial falloff's size (Blender's proportional size: the wheel, Page Up / Down)
        if (hover && io->MouseWheel != 0.0f) app_mtool_falloff_wheel(app, io->MouseWheel);
        if (igIsKeyPressed_Bool(ImGuiKey_PageUp, true)) app_mtool_falloff_wheel(app, 1.0f);
        if (igIsKeyPressed_Bool(ImGuiKey_PageDown, true)) app_mtool_falloff_wheel(app, -1.0f);
        app_transform_update(app, mx, my, io->KeyCtrl);
        float ddx = mx - s_press_x, ddy = my - s_press_y;
        if (ddx * ddx + ddy * ddy > 3.0f * 3.0f) s_manip_moved = true;
        bool released = s_tool_drag && !igIsMouseDown_Nil(ImGuiMouseButton_Left);
        bool confirm = s_tool_drag ? released : igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
        if (released && !s_manip_moved) app_transform_end(app, false); // a click on a handle: no undo step
        else if (confirm || (input_action(app, KM_MODAL_CONFIRM) && !(v->num.expr && igIsKeyPressed_Bool(ImGuiKey_Space, false))) ||
                 igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false))
            app_transform_end(app, true);
        else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL))
            app_transform_end(app, false);
        if (v->modal == MODAL_NONE) s_tool_drag = false;
        return;
    }
    s_tool_drag = false;

    // The drawn cut (BoxCutter) takes the mouse and its keys while it runs
    if (app_boxcut_active(app)) {
        app_boxcut_update(app, mx, my);
        return;
    }
    // Shift+E / Ctrl+E / Alt+E (breakdown, push, relax): the mouse sets the amount, click confirms, right click cancels.
    if (app->pose_slider) {
        // a number typed while it runs is the exact value in % (subchat AN-B: the HUD shows it); else the mouse
        ui_anim_hud_type_keys();
        float pc;
        if (anim_ui_typed_percent(ui_anim_hud_typed(), &pc)) app_pose_slider_set(app, pc / 100.0f);
        else app_pose_slider_update(app, mx);
        int end = 0;
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM) ||
            igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false))
            end = 1;
        else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL))
            end = -1;
        if (end) {
            app_pose_slider_end(app, end > 0);
            ui_anim_hud_typed_clear();
        }
        return;
    }
    // Ctrl+T / Alt+S on a curve: the tilt or radius follows the mouse, click confirms, right click cancels.
    if (app->curve_modal) {
        int end = 0;
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM) ||
            igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false))
            end = 1;
        else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL))
            end = -1;
        app_curve_modal_update(app, mx, my, io->KeyCtrl, end);
        return;
    }
    // Ctrl+Alt+S: the B-Bone display size follows the mouse, click confirms, right click cancels.
    if (app->bbone_size_modal) {
        int end = 0;
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM) ||
            igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false))
            end = 1;
        else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL))
            end = -1;
        app_bbone_size_update(app, mx, my, end);
        return;
    }
    // F / Shift+F in Weight Paint: the mouse sets the brush radius or strength, click confirms, right click cancels.
    if (app->brush_modal) {
        float d = (mx - app->brush_modal_x) / (app->ui_scale > 0.0f ? app->ui_scale : 1.0f);
        bool hair = app->mode == MODE_SCULPT_CURVES, vp = app->mode == MODE_VERTEX_PAINT; // else the Weight Paint one
        float* radius = hair ? &app_hair_brush(app)->radius : vp ? &app->vbrush.radius : &app->brush.radius;
        float* strength = hair ? &app_hair_brush(app)->strength : vp ? &app->vbrush.strength : &app->brush.strength;
        GpToolSettings* gt = app->mode == MODE_PAINT_GPENCIL ? scene_gp_tool(&app->scene) : NULL;
        if (gt) {
            radius = gpx_tool_radius(gt);
            strength = &gt->strength;
        }
        if (app->brush_modal == 1) *radius = clampf(app->brush_modal_start + d, 1.0f, 500.0f);
        else *strength = clampf(app->brush_modal_start + d / 200.0f, 0.0f, 1.0f);
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM) ||
            igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false)) {
            app->brush_modal = 0;
        } else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) {
            if (app->brush_modal == 1) *radius = app->brush_modal_start;
            else *strength = app->brush_modal_start;
            app->brush_modal = 0;
        }
        if (gt) app_gpencil_shape_sync(app); // a Grease Pencil shape waiting follows the radius
        return;
    }
    if (app->circle_on) {
        circle_select_update(app, mx, my, io, hover);
        return;
    }
    if (region_modal_update(app, mx, my, io, hover)) return;
    if (rmb_lasso_update(app, mx, my, io)) return;
    // Weight Paint and Vertex Paint strokes: dabs follow the mouse until the button is released.
    if (app->stroke.active || app->vstroke.active) {
        if (igIsMouseDown_Nil(ImGuiMouseButton_Left)) app_paint_stroke_update(app, mx, my);
        else app_paint_stroke_end(app);
        return;
    }
    // Sculpt Mode: a stroke, gesture or modal (F, R, Expand, Mesh Filter) owns the mouse until it ends
    if (app_sculpt_busy(app)) {
        app_sculpt_update(app, mx, my);
        app_sculpt_hover(app, mx, my);
        return;
    }
    // Texture Paint mode: a stroke or a modal (F, Shift+F, the stencil) owns the mouse until it ends
    if (app_texpaint_busy(app)) {
        app_texpaint_update(app, mx, my);
        app_texpaint_hover(app, mx, my, true);
        return;
    }
    // Grease Pencil: a stroke or an erase drag owns the pointer until the button is released; a shape until confirmed
    if (app_gpencil_busy(app)) {
        bool shape = app->gp_draw->phase == GPP_SHAPE;
        app_gpencil_update(app, mx, my);
        // what confirmed a shape goes on: the wheel zooms, a click begins the next one, a view key turns the view
        if (!shape || app_gpencil_busy(app) || !app->gp_draw->pass_event) return;
    }
    // Grooming stroke (hair Sculpt Mode): dabs until the button is released
    if (app->hair_stroke) {
        if (igIsMouseDown_Nil(ImGuiMouseButton_Left)) app_hair_stroke_update(app, mx, my);
        else app_hair_stroke_end(app);
        return;
    }

    // Fly navigation (Unreal Engine, Source Filmmaker): holding the right button over the view looks around and
    // W/A/S/D fly (E / Q or X / Z up and down, Shift faster, the wheel sets the speed); a right click that doesn't move
    // still opens the context menu. The keyboard belongs to the flight while the button is held.
    if (s_fly != FLY_NONE) {
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Right)) {
            bool menu = s_fly == FLY_PENDING;
            if (s_fly == FLY_ACTIVE) {
                glfwSetInputMode(app->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
                if (!g_platform_synthetic_input) glfwSetCursorPos(app->window, s_fly_x, s_fly_y);
                v->header[0] = '\0';
            }
            s_fly = FLY_NONE;
            if (menu) app->open_context_menu = true;
            return;
        }
        bool wk = igIsKeyDown_Nil(ImGuiKey_W), sk = igIsKeyDown_Nil(ImGuiKey_S), ak = igIsKeyDown_Nil(ImGuiKey_A),
             dk = igIsKeyDown_Nil(ImGuiKey_D);
        bool up = igIsKeyDown_Nil(ImGuiKey_E) || igIsKeyDown_Nil(ImGuiKey_X), down = igIsKeyDown_Nil(ImGuiKey_Q) || igIsKeyDown_Nil(ImGuiKey_Z);
        s_fly_moved += fabsf(io->MouseDelta.x) + fabsf(io->MouseDelta.y);
        if (s_fly == FLY_PENDING && (s_fly_moved > 4.0f || wk || sk || ak || dk || up || down)) {
            s_fly = FLY_ACTIVE;
            if (v->camera_view) view3d_leave_camera(v);
            if (v->ortho) v->ortho = false;
            if (!g_platform_synthetic_input) glfwSetInputMode(app->window, GLFW_CURSOR, GLFW_CURSOR_DISABLED); // the mouse never hits the screen's edge
        }
        if (s_fly == FLY_ACTIVE) {
            float look = 0.35f * p->orbit_sensitivity;
            view3d_look(v, io->MouseDelta.x * look, io->MouseDelta.y * look);
            if (io->MouseWheel != 0.0f) app->walk_speed = clampf(app->walk_speed * powf(1.25f, io->MouseWheel), 0.05f, 500.0f);
            float speed = app->walk_speed * (io->KeyShift ? 4.0f : 1.0f) * (io->KeyCtrl ? 0.25f : 1.0f) * io->DeltaTime;
            float f = (wk ? 1.0f : 0.0f) - (sk ? 1.0f : 0.0f), r = (dk ? 1.0f : 0.0f) - (ak ? 1.0f : 0.0f);
            float u = (up ? 1.0f : 0.0f) - (down ? 1.0f : 0.0f);
            if (f != 0.0f || r != 0.0f || u != 0.0f) view3d_walk(v, f * speed, r * speed, u * speed);
            snprintf(v->header, sizeof v->header,
                     TR("Voo: W/A/S/D mover   E/Q subir e descer   Shift mais rápido   Roda: velocidade %.2f m/s   "
                        "solte o botão direito para parar"),
                     app->walk_speed);
        }
        return;
    }

    if (keys_ok) global_shortcuts(app, io);

    // Navigation drag in progress
    if (s_nav_button >= 0) {
        if (!igIsMouseDown_Nil(s_nav_button)) {
            s_nav_button = -1;
            v->nav = NAV_NONE;
        } else {
            float dx = io->MouseDelta.x, dy = io->MouseDelta.y;
            if (v->nav == NAV_ORBIT) {
                float k = p->orbit_sensitivity;
                if (s_nav_pivot_ok) view3d_orbit_around(v, dx * k, dy * k, s_nav_pivot);
                else view3d_orbit(v, dx * k, dy * k);
            } else if (v->nav == NAV_PAN) {
                if (v->camera_view) view3d_camera_pan(v, dx, dy); // through the camera: moves over its frame
                else view3d_pan(v, dx, dy);
            } else if (v->nav == NAV_ZOOM) {
                float d = s_nav_zoom_x ? dy - dx : dy; // Alt+right drag: right and up come closer
                float zf = expf(d * 0.01f * p->zoom_sensitivity * zoom_sign(app));
                if (v->camera_view) view3d_camera_zoom(v, zf, v->x + v->w * 0.5f, v->y + v->h * 0.5f);
                else view3d_zoom(v, zf);
            }
            return;
        }
    }

    // The Edit Mode tool of a mesh (app_meshtool.c): hover preselection and the Bisect line
    if (!app->lmb_pending && app_mtool_input(app, mx, my, hover, false)) return;

    // Left button: click selects on release; dragging draws a selection box or, with a transform tool,
    // moves what is under the mouse.
    if (app->lmb_pending) {
        float dx = mx - app->box_x0, dy = my - app->box_y0;
        if (!app->box_active && dx * dx + dy * dy > 6.0f * 6.0f) {
            if (tool_drag_begin(app)) {
                app->lmb_pending = false;
                return;
            }
            app->box_active = true;
        }
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            if (app->mode == MODE_EDIT_GPENCIL && !app_gpencil_edit_contact_end(app)) {
                // the finger turned into a navigation gesture: nothing selected
            } else if (app->box_active) box_select(app, mx, my, io);
            else if (!loop_click(app, app->box_x0, app->box_y0, io)) click_select(app, app->box_x0, app->box_y0, io->KeyShift);
            app->lmb_pending = false;
            app->box_active = false;
        }
        return;
    }

    app_mesh_pick_hover(app, mx, my, hover);
    if (hover && app->mode == MODE_SCULPT) app_sculpt_hover(app, mx, my); // the brush cursor on the surface
    if (app->mode == MODE_TEXTURE_PAINT) app_texpaint_hover(app, mx, my, hover); // the brush circle
    if (!hover) return;

    // Emulate 3 Button Mouse takes Alt+click for navigation: the loops go to double clicks, as in Blender (Shift adds,
    // Alt removes, Ctrl the ring, Shift+Ctrl toggles the ring)
    bool alt_nav = p->emulate_3button || p->nav_style != NAV_STYLE_BLENDER; // Alt+click navigates
    if (alt_nav && app_edit_mesh(app) && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left)) {
        int op = io->KeyAlt ? LOOPSEL_DESELECT : io->KeyShift ? (io->KeyCtrl ? LOOPSEL_TOGGLE : LOOPSEL_EXTEND) : LOOPSEL_SET;
        app_loop_select_click(app, mx, my, io->KeyCtrl, op);
        return;
    }
    // The navigation of other programs (Preferences > Navigation > Style, the interface presets): Alt (Houdini:
    // Space too) + left orbits, + middle pans, + right zooms
    s_nav_zoom_x = false;
    if (p->nav_style != NAV_STYLE_BLENDER) {
        bool held = io->KeyAlt || (p->nav_style == NAV_STYLE_HOUDINI && igIsKeyDown_Nil(ImGuiKey_Space) && !io->WantTextInput);
        int button = !held ? -1
                     : igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)   ? ImGuiMouseButton_Left
                     : igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false) ? ImGuiMouseButton_Middle
                     : igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)  ? ImGuiMouseButton_Right
                                                                             : -1;
        if (button >= 0) {
            start_nav(app, button, button == ImGuiMouseButton_Left ? NAV_ORBIT : button == ImGuiMouseButton_Middle ? NAV_PAN : NAV_ZOOM);
            s_nav_zoom_x = button == ImGuiMouseButton_Right;
            return;
        }
        // Unreal / SFM: the right button flies (a click without moving opens the context menu on release)
        if (p->nav_style == NAV_STYLE_FLY && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) && !io->KeyCtrl &&
            !io->KeyShift && app->mode != MODE_WEIGHT_PAINT && app->mode != MODE_VERTEX_PAINT) {
            s_fly = FLY_PENDING;
            s_fly_moved = 0.0f;
            s_fly_x = mx;
            s_fly_y = my;
            return;
        }
    }
    // Start navigation: middle mouse, or Alt+left mouse (Emulate 3 Button Mouse)
    bool mmb = igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false);
    bool alt_lmb = p->emulate_3button && io->KeyAlt && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
    if (mmb || alt_lmb) {
        start_nav(app, mmb ? ImGuiMouseButton_Middle : ImGuiMouseButton_Left,
                  io->KeyShift ? NAV_PAN : (io->KeyCtrl ? NAV_ZOOM : NAV_ORBIT));
        return;
    }
    if (io->MouseWheel != 0.0f) {
        float f = powf(0.85f, io->MouseWheel * p->zoom_sensitivity * zoom_sign(app));
        // Through the camera the wheel zooms the view of its frame and stays in it (Blender's camera zoom)
        if (v->camera_view) view3d_camera_zoom(v, f, p->zoom_to_mouse ? mx : v->x + v->w * 0.5f, p->zoom_to_mouse ? my : v->y + v->h * 0.5f);
        else if (p->zoom_to_mouse) view3d_zoom_at(v, f, mx, my);
        else view3d_zoom(v, f);
    }

    if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
        int nav = NAV_NONE;
        if (ui_object_gizmo_click(app, mx, my)) return; // the active light's or camera's gizmo
        if (ui_nav_gizmo_click(app, mx, my, &nav)) {
            if (nav != NAV_NONE) start_nav(app, ImGuiMouseButton_Left, (NavMode)nav);
            return;
        }
        if (app->mode == MODE_TEXTURE_PAINT) { // the active tool (Shift: a line from the last stroke)
            app_texpaint_press(app, mx, my);
            return;
        }
        if (app->mode == MODE_SCULPT) { // the brush (Ctrl inverts, Shift smooths), a gesture or the Mesh Filter
            app_sculpt_press(app, mx, my);
            return;
        }
        if (app->mode == MODE_VERTEX_PAINT) { // the brush paints the active color attribute
            app_paint_stroke_begin(app, mx, my);
            return;
        }
        if (app->mode == MODE_WEIGHT_PAINT) { // the brush paints; Ctrl+click picks a bone (and its group)
            if (io->KeyCtrl) app_select_bone_at(app, mx, my, false);
            else app_paint_stroke_begin(app, mx, my);
            return;
        }
        if (app->mode == MODE_PAINT_GPENCIL) { // the Draw or Erase tool (Ctrl erases)
            app_gpencil_press(app, mx, my);
            return;
        }
        if (app->mode == MODE_SCULPT_CURVES) { // the grooming brush
            app_hair_stroke_begin(app, mx, my);
            return;
        }
        // The active mesh tool's gizmo, or a tool that works on a press (Loop Cut, Knife, Poly Build, Extrude to Cursor)
        if (app_mtool_input(app, mx, my, hover, true)) return;
        // Manipulator handle under the mouse: the drag transforms right away (release confirms).
        Manip g;
        ManipPart part = app_manip(app, &g) ? manip_hit(&g, v, mx, my) : MP_NONE;
        if (part != MP_NONE) {
            // Shift+drag on an axis handle works on the two other axes, as in Blender: an arrow or a scale box
            // becomes its plane, a ring rotates about the two other axes.
            int rot_plane = -1;
            if (io->KeyShift) {
                if (part >= MP_MOVE_X && part <= MP_MOVE_Z) part = (ManipPart)(MP_MOVE_YZ + (part - MP_MOVE_X));
                else if (part >= MP_SCALE_X && part <= MP_SCALE_Z) part = (ManipPart)(MP_SCALE_YZ + (part - MP_SCALE_X));
                else if (part >= MP_ROT_X && part <= MP_ROT_Z) rot_plane = part - MP_ROT_X;
            }
            app_manip_begin(app, &g, part, mx, my);
            if (rot_plane >= 0 && v->modal != MODAL_NONE) view3d_modal_toggle_plane(v, rot_plane);
            s_tool_drag = v->modal != MODAL_NONE;
            s_manip_moved = false;
            s_press_x = mx;
            s_press_y = my;
            return;
        }
        // The velocity brush, when armed in the smoke domain's panel: the press starts a stroke
        if (app->mode == MODE_OBJECT && app_simbrush_armed() && app_simbrush_begin(app, mx, my)) return;
        // An editable motion path (off by default): a press on one of its keyed points drags that key
        // ... with the optional pose tools on: Alt + press moves the key in time, and the armed brush smooths the path
        if ((app->mode == MODE_OBJECT || app->mode == MODE_POSE) && app->paths_on && app->paths_edit && posemotion_enabled()) {
            if (io->KeyAlt && ui_trailtools_retime_begin(app, mx, my)) return;
            if (!io->KeyAlt && ui_trailtools_brush_begin(app, mx, my)) return;
        }
        if ((app->mode == MODE_OBJECT || app->mode == MODE_POSE) && app->paths_on && app->paths_edit &&
            app_trail_drag_begin(app, mx, my))
            return;
        // the arc tracker (AN-D): a press on one of its keys drags it; while picking, the click chooses the vertex
        if ((app->mode == MODE_OBJECT || app->mode == MODE_POSE) && ui_av_arc_on() && ui_av_arc_drag_begin(app, mx, my)) return;
        if (ui_av_arc_on() && ui_av_arc_picking() && ui_av_arc_pick_at(app, mx, my)) return;
        app->lmb_pending = true;
        app->box_active = false;
        app->box_x0 = mx;
        app->box_y0 = my;
        if (app->mode == MODE_EDIT_GPENCIL) app_gpencil_edit_press(app);
        return;
    }
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        // a profile with marking menus (Maya): the one of this mode and these modifiers opens under the mouse
        if (ui_marking_menu_begin(app, ImGuiMouseButton_Right, mx, my)) return;
        if ((app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT) && io->KeyCtrl) { // Ctrl+right click: Sample Weight / Color
            app_paint_sample(app, mx, my);
            return;
        }
        if (io->KeyCtrl && app_edit_curve(app)) { // Ctrl+right click adds a curve point, as in Blender
            app_curve_add_vertex(app, mx, my);
            return;
        }
        if (io->KeyCtrl && rmb_lasso_wanted(app)) { // Ctrl+right: a drag is the lasso; a click, Extrude to Cursor in a mesh
            rmb_lasso_begin(mx, my);                 // (mesh.dupli_extrude_cursor) or the context menu
            return;
        }
        if (io->KeyShift) { // Shift+right click places the 3D cursor, as in Blender
            app_cursor_place(app, mx, my);
            return;
        }
        app->open_context_menu = true; // Blender's left-click-select keymap: right click opens the context menu
        return;
    }

    if (!keys_ok) return;
    bool editing = app_edit_mesh(app) != NULL;
    Armature* edit_arm = app_edit_armature(app);
    bool posing = app_pose_armature(app) != NULL, painting = app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT ||
                                                       app->mode == MODE_SCULPT_CURVES;
    bool sculpting = app->mode == MODE_SCULPT;

    if (input_action(app, KM_TOGGLE_EDIT)) app_toggle_edit_mode(app);
    if (input_action(app, KM_LOCAL_VIEW)) app_local_view_toggle(app); // Numpad /: the selection alone in this view
    if (app->mode == MODE_EDIT) { // hide / reveal mesh elements, curve points and bones (every object in the mode)
        if (input_action(app, KM_EDIT_HIDE)) app_edit_hide(app, false);
        if (input_action(app, KM_EDIT_HIDE_UNSELECTED)) app_edit_hide(app, true);
        if (input_action(app, KM_EDIT_REVEAL)) app_edit_reveal(app);
    }
    // Ctrl+Tab: Blender's mode pie (the Object Non-modal keymap, every mode); in Pose Mode it goes back to Object Mode
    // (the Pose keymap's posemode_toggle)
    if (input_action(app, KM_MODE_POSE_TOGGLE)) {
        if (app->mode == MODE_POSE || !ui_mode_pie_open(app, mx, my)) app_toggle_pose_mode(app);
    }
    if (sculpting) { // Sculpt Mode's keys take G, R, S, A, X... (KMC_SCULPT); the views and modes stay
        app_sculpt_keys(app, mx, my);
    } else if (app->mode == MODE_TEXTURE_PAINT) { // the Texturing tools (KMC_TEXPAINT) take 1-6, Delete, F...
        app_texpaint_keys(app, mx, my);
    } else if (app->mode == MODE_PAINT_GPENCIL) { // Draw Mode (KMC_GPENCIL); G / R / S, X... do nothing in it
        app_gpencil_keys(app, mx, my);
    } else if (app->mode == MODE_EDIT_GPENCIL) { // KMC_GPENCIL_EDIT: the strokes' keys, nothing that acts on objects
        app_gpencil_edit_keys(app);
    } else {
        if (!painting) {
            if (input_action(app, KM_GRAB)) app_transform_begin(app, MODAL_GRAB, N_("Mover"));
            if (input_action(app, KM_ROTATE)) app_transform_begin(app, MODAL_ROTATE, N_("Rotacionar"));
            if (input_action(app, KM_SCALE)) app_transform_begin(app, MODAL_SCALE, N_("Escalar"));
        }
        if (input_action(app, KM_ADD_MENU)) {
            if (edit_arm) app_bone_add(app); // Shift+A in an armature adds a bone right away, as in Blender
            else if (!posing && !painting) app->open_add_menu = true;
        }
        if (input_action(app, KM_SELECT_ALL)) app_select_all(app, 0);
        if (input_action(app, KM_DESELECT_ALL)) app_select_all(app, 1);
        if (input_action(app, KM_SELECT_INVERT)) app_select_all(app, 2);
        if (!painting && input_action(app, KM_SELECT_CIRCLE)) input_circle_begin(app);
        if (!painting && input_action(app, KM_SELECT_BOX)) input_box_begin(app);
        if (!painting && input_action(app, KM_TOOL_LAST)) input_tool_last(app);
        if (input_action(app, KM_VIEW_UNDO)) app_view_undo(app, false);
        if (input_action(app, KM_VIEW_REDO)) app_view_undo(app, true);
        if (!painting && input_action(app, KM_REPEAT_LAST)) ui_command_repeat(app);
        bool bigger = input_action(app, KM_GIZMO_BIGGER), smaller = input_action(app, KM_GIZMO_SMALLER);
        if (bigger || smaller) {
            Prefs* pr = &app->prefs; // Maya's + and -: the manipulator's size, kept in the preferences
            pr->gizmo_size = clampf(pr->gizmo_size + (bigger ? 10.0f : -10.0f), 10.0f, 200.0f);
            app_prefs_changed(app);
            app_set_status(app, TR("Tamanho do manipulador: %.0f"), pr->gizmo_size);
        }
        if (!painting && input_action(app, KM_SELECT_LASSO)) input_lasso_begin(app);
        if (input_action(app, KM_DELETE)) app_delete_selected(app);
        // The toolbar's tools by key (Maya's and Unreal's Q / W / E / R; unbound in Blender's keymap)
        static const int tool_keys[TOOL_COUNT] = { KM_TOOL_SELECT, KM_TOOL_MOVE, KM_TOOL_ROTATE, KM_TOOL_SCALE, KM_TOOL_TRANSFORM };
        for (int t = 0; t < TOOL_COUNT; t++)
            if (input_action(app, tool_keys[t])) {
                app->tool = t;
                if (editing) app_mesh_tool_set(app, MTOOL_NONE);
            }
    }
    // A shading mode by key (Maya's 4 / 5 / 6 / 7, Unreal's Alt+2 / 3 / 4)
    static const int shading_keys[4][2] = { { KM_SHADING_WIREFRAME, VP_WIREFRAME }, { KM_SHADING_SOLID, VP_SOLID },
                                             { KM_SHADING_MATERIAL, VP_MATERIAL }, { KM_SHADING_RENDERED, VP_RENDERED } };
    for (int k = 0; k < 4; k++)
        if (input_action(app, shading_keys[k][0]) && v->shading != shading_keys[k][1]) {
            v->shading_prev = v->shading;
            v->shading = shading_keys[k][1];
        }
    if (input_action(app, KM_CONTEXT_MENU)) app->open_context_menu = true;
    if (input_action(app, KM_XRAY)) { // Alt+Z: the X-ray of the shading in use (Wireframe has its own)
        if (v->shading == VP_WIREFRAME) v->shade.xray_wire = !v->shade.xray_wire;
        else v->xray = !v->xray;
    }
    if (input_action(app, KM_SHADING_PIE)) ui_shading_pie_open(app, mx, my);
    if (input_action(app, KM_SHADING_WIRE_TOGGLE)) shading_toggle(&v->shading, &v->shading_prev, VP_WIREFRAME);
    if (input_action(app, KM_OVERLAYS_TOGGLE)) v->ov.show = !v->ov.show;
    if (input_action(app, KM_SIDEBAR)) app->view.side.open = !app->view.side.open; // this view's side panel
    if (input_action(app, KM_TOOLBAR)) app->hide_toolbar = !app->hide_toolbar;
    if (app->mode == MODE_OBJECT) {
        if (input_action(app, KM_CLEAR_LOCATION)) app_clear_transform(app, KEY_LOC);
        if (input_action(app, KM_CLEAR_ROTATION)) app_clear_transform(app, KEY_ROT);
        if (input_action(app, KM_CLEAR_SCALE)) app_clear_transform(app, KEY_SCALE);
    } else if (posing) {
        if (input_action(app, KM_POSE_CLEAR_LOCATION)) app_clear_transform(app, KEY_LOC);
        if (input_action(app, KM_POSE_CLEAR_ROTATION)) app_clear_transform(app, KEY_ROT);
        if (input_action(app, KM_POSE_CLEAR_SCALE)) app_clear_transform(app, KEY_SCALE);
    }

    Curve* edit_curve = app_edit_curve(app);
    if (edit_curve) {
        if (input_action(app, KM_EXTRUDE)) app_curve_extrude(app);
        if (input_action(app, KM_EDIT_DUPLICATE)) app_curve_duplicate(app);
        if (input_action(app, KM_SELECT_LINKED)) app_curve_select_linked(app, false, mx, my, false);
        if (input_action(app, KM_SELECT_LINKED_PICK)) app_curve_select_linked(app, true, mx, my, false);
        if (input_action(app, KM_DESELECT_LINKED_PICK)) app_curve_select_linked(app, true, mx, my, true);
        if (input_action(app, KM_CURVE_HANDLE_MENU)) app->open_curve_handle_menu = true;
        if (input_action(app, KM_CURVE_CYCLIC)) app_curve_toggle_cyclic(app);
        if (input_action(app, KM_CURVE_MAKE_SEGMENT)) app_curve_make_segment(app);
        if (input_action(app, KM_CURVE_TILT)) app_curve_modal_begin(app, 1, mx, my);
        if (input_action(app, KM_CLEAR_SCALE)) app_curve_modal_begin(app, 2, mx, my); // Alt+S: Blender's shrink / fatten
    }
    if (editing || edit_arm) {
        if (input_action(app, KM_EXTRUDE)) app_extrude(app);
        if (input_action(app, KM_EDIT_DUPLICATE)) app_edit_duplicate(app);
        if (editing) {
            if (input_action(app, KM_SELECT_VERTEX)) app_set_select_mode(app, SELECT_VERTEX);
            if (input_action(app, KM_SELECT_EDGE)) app_set_select_mode(app, SELECT_EDGE);
            if (input_action(app, KM_SELECT_FACE)) app_set_select_mode(app, SELECT_FACE);
            if (input_action(app, KM_EDGE_MENU)) app->open_edge_menu = true;
            if (input_action(app, KM_UV_MENU)) app->open_uv_menu = true;
            if (input_action(app, KM_SELECT_LINKED)) app_select_linked(app, false, false);
            if (input_action(app, KM_SELECT_LINKED_PICK)) app_select_linked(app, true, false);
            if (input_action(app, KM_DESELECT_LINKED_PICK)) app_select_linked(app, true, true);
            if (input_action(app, KM_MERGE_MENU)) app_merge_open_menu(app);
            if (input_action(app, KM_MERGE_DISTANCE)) app_merge_distance_modal(app);
            if (input_action(app, KM_TARGET_WELD)) app_merge_target_weld(app);
        } else {
            if (input_action(app, KM_BONE_PARENT_SET)) app->open_parent_menu = true;
            if (input_action(app, KM_BONE_PARENT_CLEAR)) app->open_clear_parent_menu = true;
            if (input_action(app, KM_BONE_EXTRUDE_FORKED)) app_extrude_forked(app);
            if (input_action(app, KM_ARM_MIRROR_X)) app_mirror_toggle(app);
            if (input_action(app, KM_ARM_SYMMETRIZE)) app_symmetrize(app);
            if (input_action(app, KM_BONE_BBONE_SIZE)) app_bbone_size_begin(app);
        }
    } else if (posing) {
        if (input_action(app, KM_POSE_INSERT_KEY)) app_insert_keyframe(app);
        if (input_action(app, KM_POSE_DELETE_KEY)) app_delete_keyframe(app);
        if (input_action(app, KM_POSE_KEY_MENU)) app->open_key_menu = true;
        if (input_action(app, KM_POSE_COPY)) app_pose_copy(app);
        if (input_action(app, KM_POSE_PASTE)) app_pose_paste(app, false);
        if (input_action(app, KM_POSE_PASTE_FLIPPED)) app_pose_paste(app, true);
        if (input_action(app, KM_POSE_BREAKDOWN)) app_pose_slider_begin(app, POSE_SLIDER_BREAKDOWN);
        if (input_action(app, KM_POSE_PUSH)) app_pose_slider_begin(app, POSE_SLIDER_PUSH);
        if (input_action(app, KM_POSE_RELAX)) app_pose_slider_begin(app, POSE_SLIDER_RELAX);
        if (input_action(app, KM_POSE_SELECT_MIRROR)) app_select_mirror(app, false);
        if (input_action(app, KM_POSE_HIDE)) app_bones_hide(app, true, false);
        if (input_action(app, KM_POSE_HIDE_OTHERS)) app_bones_hide(app, true, true);
        if (input_action(app, KM_POSE_UNHIDE)) app_bones_hide(app, false, false);
        if (input_action(app, KM_POSE_MIRROR_X)) app_mirror_toggle(app);
        if (input_action(app, KM_POSE_MESH_PICK)) app_mesh_pick_toggle(app);
        if (input_action(app, KM_POSE_BBONE_SIZE)) app_bbone_size_begin(app);
    } else if (painting) {
        if (input_action(app, KM_BRUSH_RADIUS)) app_brush_modal_begin(app, 1);
        if (input_action(app, KM_BRUSH_STRENGTH)) app_brush_modal_begin(app, 2);
        if (input_action(app, KM_PAINT_SAMPLE)) { // S: the weight or color under the mouse
            ImGuiIO* sio = igGetIO_Nil();
            app_paint_sample(app, sio->MousePos.x, sio->MousePos.y);
        }
        if (app->mode == MODE_VERTEX_PAINT && input_action(app, KM_VPAINT_SET_COLOR)) app_vpaint_fill(app);
    } else if (sculpting) {
        // above (app_sculpt_keys)
    } else {
        // The profile's behavior (Maya's F9 / F10 / F11): the select mode keys enter Edit Mode from Object Mode. Only
        // the first shortcut of each (the second is the number row, another thing in Maya).
        if (app->component_direct && app->mode == MODE_OBJECT && s->active >= 0 && s->active < s->object_count &&
            s->objects[s->active].type == OBJ_MESH && s->objects[s->active].selected) {
            static const int keys[3] = { KM_SELECT_VERTEX, KM_SELECT_EDGE, KM_SELECT_FACE };
            static const SelectMode modes[3] = { SELECT_VERTEX, SELECT_EDGE, SELECT_FACE };
            for (int k = 0; k < 3; k++) {
                bool injected = app->inject_action == keys[k]; // picked in a menu (the marking menu's Vertex / Edge / Face)
                if (!injected && !chord_pressed(app, app->prefs.keymap.chord[keys[k]][0], false, false)) continue;
                if (injected) app->inject_action = -1;
                app_toggle_edit_mode(app);
                if (app->mode == MODE_EDIT) app_set_select_mode(app, modes[k]);
                break;
            }
        }
        if (input_action(app, KM_PARENT_SET)) {
            if (app->parent_direct && app->mode == MODE_OBJECT) app_parent_set(app, PARENT_OP_OBJECT); // Maya's P
            else app->open_parent_menu = true;
        }
        if (input_action(app, KM_PARENT_CLEAR)) app->open_clear_parent_menu = true;
        if (input_action(app, KM_APPLY_MENU) && app->mode == MODE_OBJECT) app->open_apply_menu = true;
        if (app->mode == MODE_OBJECT) {
            if (input_action(app, KM_CLEAR_ALL_TRANSFORMS)) app_clear_transform(app, KEY_ALL);
            if (input_action(app, KM_GROUP)) app_object_group(app);
            if (input_action(app, KM_UNGROUP)) app_object_ungroup(app);
            if (input_action(app, KM_DELETE_HISTORY)) app_object_delete_history(app, false, false);
            if (input_action(app, KM_DELETE_HISTORY_KEEP)) app_object_delete_history(app, true, false);
            if (input_action(app, KM_ORIGIN_CENTER)) app_object_origin(app, OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_BOUNDS);
            if (input_action(app, KM_AFFECT_ORIGINS)) app_object_affect_origins(app, !app->affect_origins);
        }
        if (input_action(app, KM_JOIN)) app_join(app);
        if (input_action(app, KM_COLL_MOVE)) app_coll_open_menu(app, false); // M: Move to Collection
        if (input_action(app, KM_COLL_LINK)) app_coll_open_menu(app, true);  // Shift+M: Link to Collection
        if (input_action(app, KM_COLL_NEW) && scene_selected_count(s) > 0)   // Ctrl+G: New Collection with the selection
            app_coll_new_with_selected(app, s->colls.active, "Collection", false);
        if (input_action(app, KM_MERGE_MESHES)) app_merge_meshes_modal(app);
        if (input_action(app, KM_DUPLICATE)) app_duplicate_selected(app, true);
        if (input_action(app, KM_DUPLICATE_LINKED)) app_duplicate_linked(app);
        if (input_action(app, KM_COPY_OBJECTS)) app_copy_objects(app);
        if (input_action(app, KM_PASTE_OBJECTS)) app_paste_objects(app);
        // Bool Tool (Ctrl+Shift+Numpad: modifiers kept; Ctrl+Numpad: applied) and the drawn cut
        static const int bool_keys[8] = { KM_BOOL_DIFFERENCE, KM_BOOL_UNION, KM_BOOL_INTERSECT, KM_BOOL_SLICE,
                                          KM_BOOL_AUTO_DIFFERENCE, KM_BOOL_AUTO_UNION, KM_BOOL_AUTO_INTERSECT, KM_BOOL_AUTO_SLICE };
        for (int k = 0; k < 8; k++)
            if (input_action(app, bool_keys[k])) app_bool_tool(app, k % 4, k < 4);
        if (input_action(app, KM_BOXCUT)) app_boxcut_begin(app);
        if (input_action(app, KM_INSERT_KEY)) app_insert_keyframe(app);
        if (input_action(app, KM_INSERT_KEY_LOC)) app_insert_keyframe_channels(app, KEY_LOC); // Maya's Shift+W / E / R
        if (input_action(app, KM_INSERT_KEY_ROT)) app_insert_keyframe_channels(app, KEY_ROT);
        if (input_action(app, KM_INSERT_KEY_SCALE)) app_insert_keyframe_channels(app, KEY_SCALE);
        if (input_action(app, KM_KEY_SELECTED)) ui_channel_box_key_selected(app); // Maya's Key Selected (the Channel Box)
        if (input_action(app, KM_DELETE_KEY)) app_delete_keyframe(app);
        if (input_action(app, KM_KEY_MENU)) app->open_key_menu = true;
        if (input_action(app, KM_HIDE)) {
            for (int i = 0; i < s->object_count; i++)
                if (s->objects[i].selected) { s->objects[i].hide = true; s->objects[i].selected = false; }
            undo_push(app, N_("Ocultar"));
        }
        if (input_action(app, KM_HIDE_UNSELECTED)) app_hide_unselected_objects(app);
        if (input_action(app, KM_UNHIDE)) {
            for (int i = 0; i < s->object_count; i++)
                if (s->objects[i].hide) { s->objects[i].hide = false; s->objects[i].selected = true; }
            undo_push(app, N_("Reexibir"));
        }
    }

    if (input_action(app, KM_VIEW_CAMERA)) app_view_camera_key(app);
    if (input_action(app, KM_OBJECT_AS_CAMERA)) app_set_active_as_camera(app);
    if (input_action(app, KM_CAMERA_TO_VIEW)) app_camera_to_view(app);
    if (input_action(app, KM_VIEW_FRONT)) view3d_axis_view(v, 1, false);
    if (input_action(app, KM_VIEW_BACK)) view3d_axis_view(v, 1, true);
    if (input_action(app, KM_VIEW_RIGHT)) view3d_axis_view(v, 3, false);
    if (input_action(app, KM_VIEW_LEFT)) view3d_axis_view(v, 3, true);
    if (input_action(app, KM_VIEW_TOP)) view3d_axis_view(v, 7, false);
    if (input_action(app, KM_VIEW_BOTTOM)) view3d_axis_view(v, 7, true);
    if (input_action(app, KM_VIEW_PERSP_ORTHO)) {
        v->ortho = !v->ortho;
        v->auto_ortho = false;
    }
    // Numpad 4/6/8/2: orbit in 15 degree steps (Blender's default Orbit Steps)
    float step = TL_DEG2RAD(15.0f) / 0.0075f; // view3d_orbit takes pixels at 0.0075 rad each
    if (input_action(app, KM_VIEW_ORBIT_LEFT)) view3d_orbit(v, -step, 0.0f);
    if (input_action(app, KM_VIEW_ORBIT_RIGHT)) view3d_orbit(v, step, 0.0f);
    if (input_action(app, KM_VIEW_ORBIT_UP)) view3d_orbit(v, 0.0f, -step);
    if (input_action(app, KM_VIEW_ORBIT_DOWN)) view3d_orbit(v, 0.0f, step);
    if (input_action(app, KM_VIEW_SELECTED)) app_frame_selected(app);
    if (input_action(app, KM_VIEW_ALL)) app_frame_all(app);
    if (input_action(app, KM_SNAP_MENU)) app->open_snap_menu = true;
    if (input_action(app, KM_PIVOT_MENU)) app->open_pivot_menu = true;
    if (input_action(app, KM_ORIENT_MENU)) app->open_orient_menu = true;
    if (input_action(app, KM_WALK)) walk_begin(app);
    if (app->mode != MODE_SCULPT && input_action(app, KM_CURSOR_RESET)) { // Shift+C is the Crease brush there
        s->cursor = v3(0, 0, 0);
        s->cursor_rot = v3(0, 0, 0);
        app_frame_all(app);
    }
}
