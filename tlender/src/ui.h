// UI internals shared by ui.c (editors, menus, top/status bars), ui_theme.c (theme and Blender-style widgets)
// and ui_prefs.c (Preferences window).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "icons.h"
#include "num_limits.h" // soft and hard ranges of the number fields (UI_HARD_RANGE, ui_next_limits...)
#include "keymap.h"
#include "ui_toolbar_layout.h"
#include "ui_drag.h"

// ---------------------------------------------------------------------------
// Search in every menu and dropdown (ui_filter.c), as in Blender 4.x: typing in an open menu, context menu or
// dropdown filters its items (submenus open in place, so it finds items at any depth); a long dropdown shows the
// field from the start. Up / Down, Enter, Backspace, Esc clears. The macros route the ImGui calls of every UI file
// through it; a custom item calls ui_filter_item before drawing (UI_FILTER_HIDE: skip it), draws the label from
// ui_filter_label and calls ui_filter_item_drawn after, and treats UI_FILTER_PICK as clicked.
// ---------------------------------------------------------------------------
enum { UI_FILTER_DRAW = 0, UI_FILTER_HIDE, UI_FILTER_MATCH, UI_FILTER_HIGHLIGHT, UI_FILTER_PICK };
int ui_filter_item(const char* label);
void ui_filter_item_drawn(int r);
const char* ui_filter_label(const char* label, char* buf, size_t cap);
bool ui_filter_active(void);           // searching the popup being drawn now
bool ui_filter_typing(void);           // a query is typed (Up / Down are the search's, not the menu's)
bool ui_filter_menu_begin(const char* label, bool enabled); // true: a submenu opened in place (pair with igEndMenu)
void ui_filter_menu_opened(const char* label); // a real submenu opened (pair with igEndMenu)
// The key of an item of the menus being drawn, for Preferences > Customize (hidden items): "m:<root>|<submenu>|<item>"
// in msgids (root: the registered menu, else the first popup). False outside a menu.
bool ui_menu_custom_key(const char* label, char* out, size_t cap);
void ui_filter_new_frame(bool keys_free); // ui_input_new_frame: the typed characters go to the query
bool ui_search_window_active(ImGuiID window); // a ui_search_begin field searches that popup already
bool ui_begin_menu_f(const char* label, bool enabled);
void ui_end_menu_f(void);
bool ui_menu_item_f(const char* label, const char* shortcut, bool selected, bool enabled);
bool ui_selectable_f(const char* label, bool selected, ImGuiSelectableFlags flags, ImVec2_c size);
bool ui_selectable_ptr_f(const char* label, bool* selected, ImGuiSelectableFlags flags, ImVec2_c size);
void ui_separator_f(void);
void ui_separator_text_f(const char* label);
bool ui_begin_combo_f(const char* label, const char* preview, ImGuiComboFlags flags);
void ui_end_combo_f(void);
bool ui_combo_arr_f(const char* label, int* current, const char* const items[], int count, int height);
#define igBeginMenu(...) ui_begin_menu_f(__VA_ARGS__)
#define igEndMenu() ui_end_menu_f()
#define igMenuItem_Bool(...) ui_menu_item_f(__VA_ARGS__)
#define igSelectable_Bool(...) ui_selectable_f(__VA_ARGS__)
#define igSelectable_BoolPtr(...) ui_selectable_ptr_f(__VA_ARGS__)
#define igSeparator() ui_separator_f()
#define igSeparatorText(...) ui_separator_text_f(__VA_ARGS__)
#define igBeginCombo(...) ui_begin_combo_f(__VA_ARGS__)
#define igEndCombo() ui_end_combo_f()
#define igCombo_Str_arr(...) ui_combo_arr_f(__VA_ARGS__)

// ---------------------------------------------------------------------------
// Ctrl+C / Ctrl+V over number and color fields (ui_clip.c), as in Blender: the macros run the hook after the ImGui call
// (a macro doesn't expand inside its own expansion, so the call is ImGui's). Ctrl+Alt copies / pastes the vector.
// ---------------------------------------------------------------------------
bool ui_field_float_hook(bool changed, float* v, int n);
bool ui_field_int_hook(bool changed, int* v, int n);
bool ui_field_scalar_hook(bool changed, int type, void* v);
bool ui_field_color_hook(bool changed, float* v, int n);
// Separate fields of one vector (ui_prop_vec3): Ctrl+Alt+C / V over any of them takes the whole vector.
void ui_field_vector_begin(float* v, int n);
void ui_field_vector_end(void);
bool ui_field_hovered_recently(void); // a field was under the mouse: Ctrl+C / Ctrl+V are its own (the keymap waits)
// Animatable properties (ui_animprop.c, animprop.h): every field whose value is a registered property is colored by its
// state (keyed, animated, changed, driven) and answers I / Alt+I / Shift+Alt+I, Ctrl+D / Ctrl+Alt+D and the right-click
// menu. ui_ap_pre runs before the ImGui call (the colors), ui_ap_post after it (inside the hooks below).
int ui_ap_pre(const void* v, uint32_t mask);
bool ui_ap_post(const void* v, uint32_t mask, int n, bool changed); // returns changed
void ui_ap_edited(const void* v, uint32_t mask);  // a custom widget changed the value (Auto Keying)
void ui_ap_edited_value(const void* v, uint32_t mask, float value); // the same, the value still on a copy
void ui_ap_no_colors_next(void);                  // the next field paints its own background (ui_ap_color)
// The next widget drawn on stand_in (a copy: an int for a byte enum) is the property at real (mask: a flag bit)
void ui_ap_alias(const void* stand_in, const void* real, uint32_t mask);
const void* ui_ap_real(const void* v, uint32_t* mask); // the value a widget's pointer stands for (its alias)
uint32_t ui_ap_color(const void* v, uint32_t mask, bool hovered); // the state's background (0: none)
bool ui_ap_hovered_recently(void);                // the keymap leaves I and Ctrl+D to the field
// Extra items for the right-click menu of the next fields (until ui_ap_menu_extra_clear): fn draws them with a copy of
// ctx (at most 32 bytes) when the menu was opened on one of those fields. The node inputs' "Expose as parameter".
typedef void (*UiApExtraFn)(App* app, const void* ctx);
void ui_ap_menu_extra(UiApExtraFn fn, const void* ctx, size_t size);
void ui_ap_menu_extra_clear(void);
bool ui_ap_menu_open(void); // the animatable field's right-click menu is open
#define igDragFloat(label, v, ...) ui_field_float_hook((ui_ap_pre((v), 0), igDragFloat(label, v, __VA_ARGS__)), (v), 1)
#define igDragFloat2(label, v, ...) ui_field_float_hook((ui_ap_pre((v), 0), igDragFloat2(label, v, __VA_ARGS__)), (v), 2)
#define igDragFloat3(label, v, ...) ui_field_float_hook((ui_ap_pre((v), 0), igDragFloat3(label, v, __VA_ARGS__)), (v), 3)
#define igDragFloat4(label, v, ...) ui_field_float_hook((ui_ap_pre((v), 0), igDragFloat4(label, v, __VA_ARGS__)), (v), 4)
#define igDragInt(label, v, ...) ui_field_int_hook((ui_ap_pre((v), 0), igDragInt(label, v, __VA_ARGS__)), (v), 1)
#define igDragInt2(label, v, ...) ui_field_int_hook((ui_ap_pre((v), 0), igDragInt2(label, v, __VA_ARGS__)), (v), 2)
#define igDragScalar(label, type, v, ...)     ui_field_scalar_hook((ui_ap_pre((v), 0), igDragScalar(label, type, v, __VA_ARGS__)), (type), (v))
#define igColorEdit3(label, v, flags) ui_field_color_hook((ui_ap_pre((v), 0), igColorEdit3(label, v, flags)), (v), 3)
#define igColorEdit4(label, v, flags) ui_field_color_hook((ui_ap_pre((v), 0), igColorEdit4(label, v, flags)), (v), 4)
// Blender's drag toggle (ui_dragtoggle.c): a checkbox flips when pressed and, the button held, the checkboxes the
// mouse passes over take the same state. Custom toggles (the Outliner's columns) call ui_drag_toggle after drawing
// themselves (their item the last one): true when they must flip now (pressed, or the drag from another of the same
// kind went over them); ui_drag_toggle_started_here: the click ImGui reports at the release of the one that started
// it (it already flipped at the press: ignore it).
enum { UI_DT_CHECKBOX = 1, UI_DT_OUTLINER = 100 /* + the column */, UI_DT_STACK = 200 /* + the button */ };
bool ui_drag_toggle(int kind, bool on);
bool ui_drag_toggle_started_here(void);
bool ui_checkbox_hook(bool clicked, bool* v);
void ui_drag_toggle_end_frame(void);
#define igCheckbox(label, v) ui_checkbox_hook((ui_ap_pre((v), 0), igCheckbox(label, v)), (v))

#define COL32(r, g, b, a)((ImU32)(((ImU32)(a) << 24) | ((ImU32)(b) << 16) | ((ImU32)(g) << 8) | ((ImU32)(r))))
#define V2(x, y) ((ImVec2_c){ (float)(x), (float)(y) })
#define V4(x, y, z, w) ((ImVec4_c){ (float)(x), (float)(y), (float)(z), (float)(w) })

// ---------------------------------------------------------------------------
// Theme (ui_theme.c)
// ---------------------------------------------------------------------------

#include "theme.h" // Theme, the presets and the editable colors

extern Theme g_theme;
extern ThemeMetrics g_theme_metrics; // the measures in use (ui_setup_style)
void theme_load_preset(int preset);
void theme_build(const struct Prefs* p, Theme* out); // the preset of p and its edited colors
ImU32 theme_with_alpha(ImU32 c, float a);
// The box of a box selection, as Blender draws it: a light fill and a dashed outline. a, b: the press point and the
// mouse, in any order (ui_select_box_rect in ui_drag.h normalizes and clips).
void ui_select_box(ImDrawList* dl, ImVec2_c a, ImVec2_c b);
void ui_select_box_rect_draw(ImDrawList* dl, const float r[4]); // x0, y0, x1, y1

// ---------------------------------------------------------------------------
// Blender-style widgets (ui_theme.c)
// ---------------------------------------------------------------------------

float ui_s(void); // current UI scale
float ui_font_px(float px); // the igPushFont size for text of exactly px pixels (no style/DPI/window scale on top)

// Collapsible panel with a header (arrow + label). Sub-panels nest. Returns true when open; always pair with
// ui_panel_end(). header_toggle (optional) draws a checkbox in the header, like Blender's "Denoising".
bool ui_panel_begin(const char* id, const char* label, bool default_open, bool* header_toggle);
void ui_panel_end(void);
// The in-app tests list the panels drawn (app_smoke.c): fn gets every panel's id and its label's msgid; NULL stops.
void ui_panel_set_recorder(void (*fn)(const char* id, const char* label));
// Shows a tab of every Properties editor by its code ("object", "data", "bone", "bone_constraints", "material",
// "scene", "view_layer", "render", "modifiers", "output"); false: no such code.
bool ui_properties_show_tab(const char* code);
// The optional pose and motion tools (ui_charmap.c; plan Part 15): the switch in Preferences > Animation and, with it
// on, the Character definition panel of an armature's Data tab. Off, the panel draws nothing.
void ui_posemotion_prefs(App* app);
void ui_charmap_armature_panel(App* app, int object, Armature* a);
void ui_skin_layers_panel(App* app, Mesh* m); // I19: "Camadas de pesos" of a mesh's Data tab (ui_skin.c)
void ui_poseinterp_panel(App* app, int object); // I22: "Corretivas por pose" of a mesh's Data tab (ui_poseinterp.c)
void ui_lipsync_panel(App* app, int object);    // I16: "Lip sync" of a mesh's Data tab (ui_lipsync.c)
void ui_shots_panel(App* app);                  // P4: "Shots" of the Output tab (ui_shots.c)
void ui_takes_panel(App* app);                  // I37: "Takes" of the Output tab (ui_takes.c)
// The scenes of the file (ui_scenes.c): the Scene / View Layer selectors of the top bar, Properties > Scene's panels
// (the file's scenes, the embedded scenes) and Properties > View Layer
float ui_scene_selector_width(App* app);
void ui_scene_selector_draw(App* app, float width, float right);
void ui_scenes_scene_tab(App* app);
void ui_view_layer_tab(App* app);
// I49: the episode panel (ui_episode.c), a window listing a series episode's scenes from its folders (read only)
void ui_episode_open(App* app);
void ui_episode_draw(App* app);
void ui_episode_close(void);
void ui_episode_set_root(const char* root, int year, int number);
int ui_episode_shot_count(int* with_playblast, bool* is_open); // -1: not read yet
// I15: live capture (ui_livecap.c): Window > Captura ao vivo; the VMC protocol received, the character and the face
// posed live, a take turned into keys
typedef struct LiveCapStats {
    bool connected, recording, has_report;
    int packets, source_object, delay_count;
    double delay_mean_ms, delay_worst_ms, take_seconds;
    int frames, source_keys, shape_keys, body_bones_keyed, layer;
} LiveCapStats;
void ui_livecap_open(App* app);
void ui_livecap_draw(App* app);   // also polls the connection, every redraw
// The phone as a virtual camera (ui_vcam.c, vcam.h): Window > Câmera virtual (celular). On the PC it waits for a phone
// and app_vcam_tick moves the camera filming every frame; on the phone the window connects and becomes the controller.
void ui_vcam_open(App* app);
void ui_vcam_draw(App* app);
void ui_artake_open(App* app); // B4: Janela > Tomada de tracking (ARCore) (ui_artake.c)
void ui_artake_draw(App* app);
void app_vcam_tick(App* app); // after the play moved the frame, before the scene is evaluated
bool ui_vcam_status(int* camera, bool* recording, bool* connected); // false while not waiting for a phone
// The window's buttons, for the smoke test (TLENDER_SMOKE=vcam): wait for a phone or stop, cancel (Esc), the port
bool ui_vcam_listen(App* app, bool on);
void ui_vcam_cancel(App* app);
int ui_vcam_port(void);
int ui_vcam_monitor_sent(void); // the camera's stills handed to the phone since it waited
void ui_vcam_set_monitor(bool on);
void ui_vcam_prefs(App* app); // Preferences > Câmera virtual: the phone's controls and their places
void ui_vcam_set_editing(bool on); // the controls' places being moved (Preferences > Editar posições na tela)
void ui_livecap_update(App* app);
bool ui_livecap_connect(App* app, int port);
void ui_livecap_disconnect(App* app);
void ui_livecap_set_targets(int body_object, int face_object);
void ui_livecap_record(App* app, bool on);
void ui_livecap_stats(LiveCapStats* st);
// MC1: the mocap sources' test window (ui_mocap_sources.c): Window > Mocap: fontes (teste); webcams, phones, the take
void ui_mocap_sources_open(App* app);
void ui_mocap_sources_draw(App* app);
int ui_mocap_sources_listed(char* names, size_t cap); // the cameras of this device: count, "name (modes); ..."
// MC6: the live body from one camera (ui_mocap_live.c): Window > Mocap: corpo ao vivo (teste); the skeleton's preview
void ui_mocap_live_open(App* app);
void ui_mocap_live_draw(App* app);
// MC11: the Mocap tab (ED_MOCAP, ui_mocap.c): the editor, its work every redraw, files dropped while it is shown, and
// what the smoke test and the tests drive.
void ui_draw_mocap(App* app, float x, float y, float w, float h);
void ui_mocap_tick(App* app);
bool ui_mocap_drop(App* app, int count, const char** paths);
// RG4 (PC): the Mocap tab on RGB MoCap's engine (ui_mocap_engine.c); the Android build keeps ui_draw_mocap
void ui_draw_mocap_engine(App* app, float x, float y, float w, float h);
#ifdef __ANDROID__
#define UI_DRAW_MOCAP ui_draw_mocap
#else
#define UI_DRAW_MOCAP ui_draw_mocap_engine
#endif
void ui_mocap_engine_tick(App* app);
bool ui_mocap_engine_drop(App* app, int count, const char** paths);
void ui_mocap_engine_describe(char* out, size_t cap);
void ui_mocap_engine_open_video(App* app, const char* path);
void ui_mocap_engine_close_video(App* app); // the tab shows no video (the list's last one removed, Limpar a lista)
int ui_mocap_engine_video_to_image_editor(App* app); // "Ver o vídeo no Image Editor": the image's index, -1
void ui_mocap_engine_set_trim(float start, float end);
void ui_mocap_engine_get_trim(float* start, float* end);
bool ui_mocap_engine_reconstruct(void); // the Reconstruct 3D button
int ui_mocap_engine_object(void);       // the armature of the last result (-1: none yet)
void ui_mocap_engine_preview_frames(int* wanted, int* shown); // the video's frame asked and shown (smoke test)
struct MocapSession* ui_mocap_engine_session(void);
struct MocapWizard* ui_mocap_wizard(void);
int ui_mocap_step(void);
void ui_mocap_set_step(int step);
int ui_mocap_add_video(const char* path, char* err, size_t cap);
void ui_mocap_describe(char* out, size_t cap);
void ui_mocap_open_step(int step);
bool ui_mocap_apply_default(App* app, char* err, size_t cap);
// Aplicar: the body and the face onto the first character of the scene (the face on that character's own face when it
// has one), chosen in the step's lists as a user does; false when the scene has no character.
bool ui_mocap_choose_character(App* app);
// Aplicar with what the step's lists show (the button)
bool ui_mocap_apply_chosen(App* app, char* err, size_t cap);
struct CharAnalysis;
bool ui_charmap_analyze(App* app, Armature* a, struct CharAnalysis* rep); // the panel's Analyze Rig (one undo step)
bool ui_charmap_pose(App* app, Armature* a, float arm_down_deg); // Put in T pose (0) / A pose (45): one undo step
int ui_charmap_clamp(App* app, Armature* a);                     // Limit the Pose: the joints brought inside their ranges
bool ui_charmap_mesh_masses(App* app, int object, Armature* a);  // Masses from the Mesh (the meshes the object deforms)
void ui_charmap_focus_panel(void);                               // the Data tab scrolls to the panel (the watched in-app test)
// The character definition's report with Check Rig (plan item AM10): the section drawn in the Check Rig panel, and
// what its list and buttons do.
struct CharCheckItem;
void ui_charmap_check_section(App* app, int object);
int ui_charmap_check(Armature* a, const struct CharCheckItem** items);
bool ui_charmap_check_select(App* app, int object, int i);
int ui_charmap_check_fix(App* app, Armature* a);
int ui_charmap_check_draw_count(void);
void ui_charmap_check_force_open(int frames); // the in-app test: the Check Rig header opens for that many frames
bool ui_charmap_check_wants_open(void);
// The correspondence screen (ui_charmap_screen.c; plan item AM7): a window with the silhouette, the roles in the color
// of their confidence and the bones; and what its buttons do.
void ui_charmap_screen_open(App* app, int object);
void ui_charmap_screen_close(void);
bool ui_charmap_screen_is_open(void);
void ui_charmap_screen_draw(App* app);
int ui_charmap_screen_draw_count(void);
void ui_charmap_screen_select_role(int role);
// The guide: the screen asks for the hips, chest, head, left upper arm, hand, thigh and foot one at a time (a click on
// the bone in the 3D view or in the list); then the rest is filled in (charmap_fill_from_picks) and analyzed.
void ui_charmap_screen_guide_start(App* app, int object);
bool ui_charmap_screen_guide_active(void);
int ui_charmap_screen_guide_step(void); // 0..CHARMAP_GUIDE_COUNT-1, -1 when the guide is off
// The bone for the current step (what a click does); finishing the last step fills the map. false when no guide.
bool ui_charmap_screen_guide_pick(App* app, Armature* a, int bone);
void ui_charmap_screen_guide_skip(App* app, Armature* a);
bool ui_charmap_screen_assign(App* app, Armature* a, int role, int bone); // bone -1 clears the role
int ui_charmap_screen_mirror(App* app, Armature* a, int from_side);      // 1 left to right, 2 right to left
bool ui_charmap_screen_save(App* app, Armature* a, const char* path);
bool ui_charmap_screen_remember(App* app, Armature* a); // kept for rigs with the same bone names
bool ui_charmap_screen_forget(App* app, Armature* a);
void ui_charmap_set_remember_dir(const char* dir);      // "": <settings folder>/charmaps (the in-app test uses its own)
bool ui_charmap_remember_dir(char* out, size_t cap);
int ui_charmap_screen_apply_library(App* app, Armature* a, int skeleton); // a known source skeleton's ready map (AM14)
// The retarget (ui_retarget.c; plan item AM11): the Retarget panel of an armature's Data tab (the armature is the
// target), the live preview and the bake on a new layer.
struct RetargetParams;
struct RetargetReport;
void ui_retarget_armature_panel(App* app, int object, Armature* a);
int ui_retarget_panel_draw_count(void);
struct RetargetParams* ui_retarget_params(App* app);
void ui_retarget_set_range(App* app, int start, int end, int step);
bool ui_retarget_set_source(App* app, int object); // -1: none
int ui_retarget_source(void);
bool ui_retarget_preview(App* app, int dst_object, bool on);
bool ui_retarget_preview_on(void);
void ui_retarget_set_rig_to_fk(bool on); // the bake switches a control rig's IK limbs (and the auto-rig's spine) to FK first
void ui_retarget_tick(App* app);
bool ui_retarget_source_beside(App* app, int dst_object);
int ui_retarget_bake(App* app, int dst_object, struct RetargetReport* rep); // frames baked on a new layer (0: nothing)
int ui_retarget_bake_quiet(App* app, int dst_object, struct RetargetReport* rep); // without its own undo step and status
// The test motion (plan items AM7 and AM14): a dummy with the SOMA skeleton is put beside the character, keyed with a
// step on the spot, made the retarget's source and the preview is switched on. Returns the dummy's object, -1.
int ui_retarget_test_motion(App* app, int dst_object);
void ui_retarget_set_contacts(int object, const unsigned char* contacts, int first_frame, int count);
const unsigned char* ui_retarget_contacts(int object, int* first, int* count); // the contacts kept for an object (NULL: none)
// RG7 (plan RG): the state the panel and the Retarget window share (retarget_job.h), and what the window adds.
struct RetargetJob;
struct RetargetJob* ui_retarget_job(App* app);
bool ui_retarget_choose_source(App* app, int object); // mapped by itself, the clip's frames read (-1: none)
bool ui_retarget_choose_target(App* app, int object);
int ui_retarget_preview_target(void);   // the target of the preview, -1 when off
bool ui_retarget_preview_planned(void); // the preview's feet planned over the clip (as the bake)
void ui_retarget_preview_refresh(App* app, bool offsets_only); // the options changed
bool ui_retarget_compare_rest(App* app, bool on); // the source in its rest, the target in what the retarget makes of it
bool ui_retarget_compare_on(void);
float ui_retarget_compare_result(float* mean, int* role); // the largest angle (degrees) between a target limb and the source's
float ui_retarget_preview_scale(void);  // target meters per source meter of the preview (0: off)
const struct RetargetReport* ui_retarget_last_report(int* layer, int* action); // NULL: none yet
void ui_retarget_set_last_report(const struct RetargetReport* rep, int layer, int action);
// The Retarget window (ui_retarget_window.c, RG7): Source -> Target, the two silhouettes, the live preview, the bake.
// It does not need Preferences > Animation > Pose and motion. Its buttons are functions the in-app test calls.
void ui_retarget_window_open(App* app, int src_object, int dst_object); // -1: keep, or guess the target
void ui_retarget_window_close(App* app);
// The menus' Retarget...: the active armature is the target, unless it is a clip of motion (then the source).
void ui_retarget_menu_open(App* app);
bool ui_retarget_window_is_open(void);
int ui_retarget_window_draw_count(void);
void ui_retarget_window_draw(App* app);
// ED_RETARGET: the same content inside an area (the editors' menu, a floating window, a workspace's area)
void ui_draw_retarget_editor(App* app, float x, float y, float w, float h);
// Called after an import added objects from `first_new` on: an armature that is a clip of motion (an RGB MoCap FBX, a
// mocap BVH) opens the window with it as the source. true when it did.
bool ui_retarget_window_offer(App* app, int first_new);
int ui_retarget_window_open_file(App* app, const char* path); // FBX or BVH from the disk as the source: its object, -1
void ui_retarget_window_select_role(int role);
void ui_retarget_window_set_compact(bool on); // only the preview, the scrub and Bake
void ui_retarget_window_force_phone(bool on);  // the in-app test: the phone's one-column layout on any screen
int ui_retarget_window_role(void);
void ui_retarget_window_pick_side(int side);            // 0 the source, 1 the target: whose bone a pick gives the role
bool ui_retarget_window_pick_bone(App* app, int side, int bone); // the selected role of that side gets the bone
int ui_retarget_window_mirror(App* app, int side, int from_side);
int ui_retarget_window_clear_map(App* app, int side); // every role of that side without a bone (0 source, 1 target, 2 both); Ctrl+Z
int ui_retarget_window_bake(App* app, struct RetargetReport* rep); // where the job says (new action or layer); frames
int ui_retarget_window_bake_batch(App* app, const int* actions, int count); // clips baked into new actions
void ui_retarget_window_set_tab(int tab); // 0 the body, 1 the face, 2 "Configurar rig"
int ui_retarget_window_tab(void);
// The Retarget window's face (ui_retarget_face.c, onda RG 3): the 52 ARKit expressions onto shape keys and bones/controls
struct RtFace;
struct FaceAnim;
struct RtFace* ui_retarget_face(App* app); // the state the window and the job share
void ui_retarget_face_draw(App* app, bool touch, float body_h);
void ui_retarget_face_target_changed(App* app, int object); // the job's target: the face follows (its map made)
void ui_retarget_face_source_changed(App* app, int object); // the body's source: an RGB MoCap FBX's face beside it
bool ui_retarget_face_set_target(App* app, int object);     // a face alone (a mesh, no armature)
bool ui_retarget_face_set_source_file(App* app, const char* path); // a .txt / .csv
bool ui_retarget_face_set_source_anim(App* app, struct FaceAnim* anim, const char* label); // taken over (the Mocap tab)
bool ui_retarget_face_set_source_mesh(App* app, int object);
void ui_retarget_face_select(int expr); // one of the character's expressions (the 52 ARKit ones, then its own; -1: none)
int ui_retarget_face_selected(void);
int ui_retarget_face_auto_map(App* app);
int ui_retarget_face_clear(App* app);    // the face's map emptied (kept for ui_retarget_face_unclear); how many
bool ui_retarget_face_unclear(App* app); // the map before the last clear back (same target)
int ui_retarget_face_add_key(App* app, const char* key); // onto the selected expression; the entry, -1
// kind -1: by the expression's group (a turn for the jaw, the eyes' looks and the tongue, else a move)
int ui_retarget_face_add_bone(App* app, const char* bone, int kind, int axis, float amount);
int ui_retarget_face_mirror(App* app, int from_side); // 0: the selected expression; 1 left > right, 2 right > left
// The modular face: an own expression made (and selected; -1 when the name is taken), a source value feeding the
// selected expression (a route; -1), a preset (mrt_face_preset_*) applied (the entries made)
int ui_retarget_face_new_expr(App* app, const char* group, const char* name);
int ui_retarget_face_add_route(App* app, int arkit, float weight);
int ui_retarget_face_apply_preset(App* app, int preset);
void ui_retarget_face_test(App* app, float v);        // the selected expression alone at v on the character (0: off)
void ui_retarget_face_preview_pose(App* app);         // the body preview posed the target: the face on it
void ui_retarget_face_preview_stop(App* app);         // the target's face as it was
bool ui_retarget_face_live(App* app, bool on);        // the face alone following the timeline (no body)
bool ui_retarget_face_live_on(void);
bool ui_retarget_face_ready(App* app);
void ui_retarget_face_tick(App* app);
// The Retarget window's profiles (ui_retarget_profile.c, onda RG 3)
void ui_retarget_profile_bar(App* app, bool touch);
bool ui_retarget_profile_save(App* app, const char* name); // into the library
bool ui_retarget_profile_auto(App* app);                   // the library's profile that fits the target, applied
bool ui_retarget_profile_apply_file(App* app, const char* path);
bool ui_retarget_profile_export(App* app, const char* path);
bool ui_retarget_profile_import(App* app, const char* path);
const char* ui_retarget_profile_applied(void); // the name of the profile on the target ("": none)
void ui_retarget_profile_set_dir(const char* dir); // the in-app test's library ("" / NULL: the settings folder's)
// The Retarget window's "Configurar rig" (ui_retarget_rig.c, 20/11/2026): per limb FK / IK, its FK controls, IK control,
// pole and IK/FK switch, and the body's control (pose_rigout.h PoseRigSetup, kept in the job and the profile)
void ui_retarget_rig_draw(App* app, bool touch, float body_h);
void ui_retarget_rig_set_mode(App* app, int limb, int mode); // limb 0 arm L, 1 arm R, 2 leg L, 3 leg R; PoseRigLimbMode
// field: 0..2 the FK control of the top / middle / end joint, 3 the IK control, 4 the pole, 5 the body; bone -1: automatic
bool ui_retarget_rig_pick(App* app, int limb, int field, int bone);
bool ui_retarget_rig_set_switch(App* app, int limb, int prop, float fk, float ik); // prop -1: automatic
int ui_retarget_rig_autofill(App* app); // the fields filled with what the rig has; how many
void ui_retarget_rig_reset(App* app);   // everything automatic
bool ui_retarget_rig_limb_ik(App* app, int limb, const char** why); // the limb goes by IK now (*why: a msgid)
// Motion Check (ui_motion_check.c; plan item AM8): the panel of an armature's Data tab and what its buttons do.
struct MotionIssue;
void ui_motion_check_armature_panel(App* app, int object, Armature* a);
int ui_motion_check_panel_draw_count(void);
int ui_motion_check_run(App* app, int object);       // how many issues over the scene's range (-1: nothing to check)
int ui_motion_check_count(void);
const struct MotionIssue* ui_motion_check_issue(int i);
bool ui_motion_check_goto(App* app, int i);          // the timeline goes to the issue's worst frame, its bone is selected
int ui_motion_check_fix(App* app, int i);            // frames keyed on the additive layer "Correção" (0: nothing)
int ui_motion_check_fix_all(App* app);
// Locks in time and Reach (ui_pose_time.c; plan item AM29): the section of the Pose by dragging tab and its actions
// (keys on the additive layer "Travas"; one undo step each).
struct PoseLockReport;
void ui_posetime_section(App* app, int object);
int ui_posetime_draw_count(void);
int ui_posetime_lock(App* app, int object, int role, int start, int end, int ease, bool rotation);
int ui_posetime_reach(App* app, int object, int role, int radius);
const struct PoseLockReport* ui_posetime_last(void);
// The tools of the editable motion path (ui_trail_tools.c; plan item AM9): smoothing brush, time handle, zoetrope.
void ui_trailtools_popover(App* app);
void ui_trailtools_draw(App* app, ImDrawList* dl);
void ui_animspace_draw(App* app, ImDrawList* dl); // the space tools' previews (ui_anim_timeline.c)
void ui_animspace_menu(App* app); // the space tools as menu entries (the Pose menu)
void ui_trailtools_set(bool brush, float radius, float strength, bool zoetrope, int count, int step, float spacing);
bool ui_trailtools_brush_armed(App* app);
int ui_trailtools_dab(App* app, float mx, float my);
bool ui_trailtools_brush_begin(App* app, float mx, float my);
void ui_trailtools_brush_update(App* app, float mx, float my);
void ui_trailtools_brush_end(App* app);
bool ui_trailtools_stroking(void);
bool ui_trailtools_retime_begin(App* app, float mx, float my);
int ui_trailtools_retime_update(App* app, float mx);
void ui_trailtools_retime_end(App* app, bool confirm);
bool ui_trailtools_retiming(void);
int ui_trailtools_zoetrope_drawn(void);
int ui_trailtools_draw_count(void);
// BVH (ui_bvh.c; plan item AM13): the File > Import / Export entries, the drop of a file and what they do.
struct BvhImportInfo;
int ui_bvh_import(App* app, const char* path, int target); // the object that holds the motion now, -1
bool ui_bvh_export(App* app, int object, const char* path);
const struct BvhImportInfo* ui_bvh_last_import(void);
void ui_bvh_import_dialog(App* app, int target);
void ui_bvh_export_dialog(App* app, int object);
void ui_bvh_menu_item(App* app, bool export_menu);
int ui_bvh_menu_draw_count(void);
bool ui_bvh_drop(App* app, int count, const char** paths);
float ui_panel_right_pad(void);
// Keeps px more on the right of the property rows drawn until the pop (room for a button after a row).
void ui_panel_push_pad(float px);
void ui_panel_pop_pad(float px);

// Property rows: label right-aligned in the left column, widget in the right column.
void ui_prop_label(const char* label);
bool ui_prop_float(const char* label, float* v, float speed, float lo, float hi, const char* fmt);
bool ui_prop_int(const char* label, int* v, float speed, int lo, int hi, const char* fmt);
// Number fields work like Blender's: a click types a value, dragging changes it (io.ConfigDragClickToInputText).
// Sliders (values in a range) do the same and show how full they are.
bool ui_slider_float(const char* id, float* v, float lo, float hi, const char* fmt);
bool ui_slider_int(const char* id, int* v, int lo, int hi, const char* fmt);
bool ui_prop_slider_float(const char* label, float* v, float lo, float hi, const char* fmt);
bool ui_prop_slider_int(const char* label, int* v, int lo, int hi, const char* fmt);
bool ui_prop_vec3(const char* label, float* v, float speed, const char* fmt, ImU32 field_bg); // 3 stacked fields
bool ui_prop_color(const char* label, float* rgb);
bool ui_prop_combo(const char* label, int* v, const char* const* items, int count);
bool ui_prop_check(const char* label, bool* v); // checkbox in the right column
bool ui_prop_text(const char* label, char* buf, int cap);

// Icon widgets
void ui_icon(IconId icon, ImU32 color); // inline item, regular size
bool ui_icon_button(const char* id, IconId icon, bool selected, const char* tooltip);
bool ui_icon_button_ex(const char* id, IconId icon, bool selected, const char* tooltip, float w, float h, float icon_px,
                       ImU32 bg, ImU32 bg_sel);
bool ui_icon_toggle(const char* id, IconId icon, bool* v, const char* tooltip);
bool ui_button(const char* label, IconId icon, float w); // icon + text button
// Menu item with an icon column; shortcut is the keymap action (-1 = none).
bool ui_menu_item(IconId icon, const char* label, int action, bool selected, bool enabled);
bool ui_menu_item_text(IconId icon, const char* label, const char* shortcut, bool selected, bool enabled);
bool ui_begin_menu(IconId icon, const char* label, bool enabled);
// Tooltip honoring the Tooltips preference; shows the shortcut of action (-1 = none). A button with an action also
// gets the right-click menu of Quick Favorites.
void ui_tooltip(const char* text, int action);
// A tooltip in parts for the last item: the title (with the category dimmed beside it), what it does, "Como usar:" and
// how, the shortcut of action (-1: none) and an extra dimmed line (NULL).
void ui_tooltip_rich(const char* title, const char* category, const char* what, const char* howto, const char* extra, int action);

// One item of a stack in Properties (ui_stack.c: modifiers, bone and object constraints), Blender's panel: a header with
// the open arrow, the type's icon, the editable name, up to 3 toggles, the menu (the caller fills the popup
// UI_STACK_MENU), remove and a grip that drags the panel to another place of the same stack. Usage:
//     ui_stack_panel_begin(&p, &e); if (igBeginPopup(UI_STACK_MENU, 0)) {...} if (p.expanded) {...settings...}
//     ui_stack_panel_end(&p, &e); then act on e (after the loop when it changes the stack).
#define UI_STACK_MENU "##stackmenu"
typedef struct UiStackToggle {
    IconId icon, icon_off; // icon_off: when off (0: the same icon, drawn unselected)
    bool on;
    const char* tip;       // translated
    const void* anim;      // the animatable flag it shows (animprop.h, with anim_mask), NULL: none
    uint32_t anim_mask;
} UiStackToggle;
typedef struct UiStackPanel {
    const char* dnd_type;  // the stack's kind ("mods", "bonecons"...): panels move only inside their own stack
    int index;             // its place in the stack (also its ImGui id)
    IconId icon;
    bool active;           // the stack's active item: the icon in icon_active_color
    ImU32 icon_active_color;
    bool error;            // a red header (Blender's: the item can't work, a target is missing)
    const char* name;
    bool expanded;
    int toggle_count;
    UiStackToggle toggles[4];
    int remove_action;     // the keymap action shown on remove's tooltip (-1)
    // drawing state
    ImVec2_c p0;
    float w;
} UiStackPanel;
typedef struct UiStackEvent {
    bool expand;           // the arrow was clicked
    bool renamed;          // Enter in the name field: the new name
    char name[64];
    int toggled;           // the toggle clicked, -1
    bool remove;
    bool hovered;          // the mouse is over the panel (the shortcuts over a panel act on it)
    bool clicked;          // the panel was clicked (make it active)
    int move_from, move_to; // a panel of this stack was dropped here: from its index to this one's (-1)
} UiStackEvent;
void ui_stack_panel_begin(UiStackPanel* p, UiStackEvent* e);
void ui_stack_panel_end(UiStackPanel* p, UiStackEvent* e);

// Registered menus: menus drawn by a function (ui.c's table), so Quick Favorites can hold them whole or one item, and
// F3 can search their items. Inside one, pair ui_begin_menu with ui_end_menu (not igEndMenu).
#define UI_MENU_DEPTH 6
typedef enum UiMenuId { UIMENU_ADD = 0, UIMENU_SNAP, UIMENU_UV, UIMENU_EDGE, UIMENU_SHADE, UIMENU_KEY, UIMENU_POSE, UIMENU_MERGE,
                        UIMENU_VIEW, UIMENU_SELECT, UIMENU_OBJECT, UIMENU_MESH, UIMENU_VERTEX, UIMENU_FACE, UIMENU_ARMATURE,
                        UIMENU_FILE, UIMENU_RECENT, UIMENU_FILE_IO, UIMENU_EDIT, UIMENU_WINDOW, UIMENU_RENDER, UIMENU_HELP,
                        UIMENU_ADD_MESH, UIMENU_ADD_CURVE, UIMENU_ADD_LIGHT, UIMENU_ADD_ARMATURE, UIMENU_ADD_HAIR, UIMENU_ADD_FIELD,
                        UIMENU_ADD_PARTICLES, UIMENU_ADD_SIM,
                        UIMENU_COUNT } UiMenuId;
// The menus F3 searches and Quick Favorites lists: the ones before the top bar's (whose items are keymap actions or
// change with the files open; an interface profile places those in its own bar, ui_menus.h).
#define UIMENU_SEARCHED UIMENU_FILE
typedef struct UiMenuDef {
    const char* id;    // stable name saved with favorites ("add")
    const char* label; // msgid
    IconId icon;
    int key;           // the keymap action that opens it (-1)
    void (*draw)(App* app);
} UiMenuDef;
const UiMenuDef* ui_menu_def(int id);
// The 3D view header's menus (ui_view3d_menus.c), like Blender's: View, Select, Add, then those of the mode (Object;
// Mesh, Vertex, Edge, Face, UV; Armature; Pose; Curve...). ui_vp_menu_begin draws a label that opens its popup (with
// one open, hovering another label switches to it, as in a menu bar); in a narrow view the header shows them all in
// one menu, where each is a submenu. Pair with ui_vp_menu_end while it returns true.
void ui_view3d_header_menus(App* app, float avail_right); // in the header window; avail_right: the x it may reach
float ui_view3d_header_menus_width(void);                 // what they took this frame
bool ui_vp_menu_begin(const char* label, const char* id);
void ui_vp_menu_end(void);
void ui_vp_view_menu(App* app); // the registered menus' items (UIMENU_VIEW...); empty outside their mode
void ui_vp_select_menu(App* app);
void ui_vp_object_menu(App* app);
void ui_vp_mesh_menu(App* app);
void ui_vp_vertex_menu(App* app);
void ui_vp_face_menu(App* app);
void ui_vp_armature_menu(App* app);
void ui_vp_pose_menu(App* app);
void ui_vp_apply_items(App* app);   // Object > Apply: the items (also the Ctrl+A popup)
int ui_menu_find(const char* id);   // -1
void ui_menu_run(App* app, int id); // draws its items here (in a popup or an open submenu)
// The material presets (material_presets.h) as menu items: a new material in the active slot (the Material tab, the
// slots menu and the Shader Editor).
void ui_material_presets_menu(App* app);
void ui_end_menu(void);
int ui_menu_root(void);             // registered menu being drawn, -1
bool ui_menu_passing(void);         // a collect or replay pass is running (nothing is drawn)
// "root|sub|...|item" (msgids) of an item drawn now in a registered menu; false outside one.
bool ui_menu_item_path(const char* label, char* out, size_t cap);
// Passes without drawing (in a hidden window): every item of a menu (path "root|sub|...", item msgid), or running the
// item at "root|sub|...|item" as if it were clicked (true when found and enabled).
typedef void (*UiMenuVisit)(void* user, const char* path, const char* item, IconId icon, int action, bool enabled);
void ui_menu_collect(App* app, int id, UiMenuVisit visit, void* user);
// "Where is it?": while the menu `root` is drawn, the submenus of "sub|...|item" (msgids) open by themselves and the
// item blinks; root -1 stops. The hits: how many frames the item was found and framed.
void ui_menu_locate(int root, const char* path);
int ui_menu_locate_hits(void);
// "Where is it?" (ui_where.c): the path of the menu item a command lives at ('a' a keymap action id, 'i' a menu item
// path); opening the menu there with the item blinking (false: in no menu, said in the status bar).
bool ui_where_find(App* app, char kind, const char* data, char* path, size_t cap);
bool ui_where_open(App* app, char kind, const char* data);
const char* ui_where_crumb(void);
void ui_where_draw(App* app);
void ui_save_toast_draw(App* app); // #165: the "Salvo" pill after a save (ui_save_toast.c)
// File > External Data and its window (ui_extdata.c, #159/#160): pack, unpack, relative paths, the missing files' search
void ui_extdata_file_menu(App* app);
void ui_extdata_draw(App* app);
void ui_extdata_open(App* app, bool search);
void ui_extdata_after_open(App* app); // an opened file: the window and the search when files are missing
void ui_extdata_file_new(App* app);   // File > New: the packed files and the search dropped
// The Text Editor (ED_TEXT, ui_text_editor.c) and the Python Console (ED_CONSOLE, ui_console.c)
void ui_draw_text_editor(App* app, float x, float y, float w, float h);
void ui_draw_console(App* app, float x, float y, float w, float h);
void ui_text_run(App* app);                          // Run Script (Alt+P): the active text, its output in the console
bool ui_console_run(App* app, const char* line);     // a line as typed in the console
// The NLA editor (ED_NLA, ui_nla.c): the objects' tracks and strips (nla.h)
void ui_draw_nla(App* app, float x, float y, float w, float h);
void ui_nla_set_active(int track, int strip);             // the strip the panel shows (-1: none)
void ui_nla_stats(int* rows, int* strips, bool* panel);   // what the editor last drew (the program's own test)
// Scripts (ui_script.c): the Scripts menu and side panel tab (only when a script filled them), the handlers
void ui_script_menu(App* app);
bool ui_script_has_panels(void);
void ui_script_sidebar_body(App* app);
void app_extensions_start(App* app);                 // runs the extensions that are on (ui_extensions.c)
void ui_prefs_extensions_section(App* app);           // Preferences > Extensions (ui_extensions.c)
void ui_script_tick(App* app);                       // every frame: the frame_change handlers
void app_script_event(App* app, const char* name);   // "load_post", "save_post"
bool ui_menu_replay(App* app, const char* path);

// Quick Favorites (ui_favorites.c), like Blender's: Q opens the list of the editor under the mouse (and of the 3D
// viewport's mode); a right click on a menu item or a button with a shortcut adds or removes it; F3 searches every
// command (shortcuts and the registered menus' items). Lists are saved in userpref.ini.
void ui_fav_item_context(App* app, int action, const char* label); // after a menu item / button: its right-click menu
void ui_fav_hideable(bool on); // set around ui_fav_item_context for a menu item: its menu offers to hide it
// Repeat Last (Blender's Shift+R, Maya's G): the last command run from a menu item, the search or a strip button.
// kind 'a': data is a keymap action id; 'i': a registered menu's item path ("root|sub|item").
void ui_command_record(App* app, char kind, const char* data);
// The same, saying where the command came from for the command history (cmd_line.h): 'm' a menu, a button or the
// search (what ui_command_record says), 'c' the command line.
void ui_command_record_from(App* app, char kind, const char* data, char source);
// The command line strip (ui_cmd_line.c): drawn in the strip's window up to the x `right`. ui_cmd_line_run is what
// Enter does: the action the text names runs over the 3D view (its KmAction; negative: cmd_line.h's codes).
void ui_cmd_line_draw(App* app, float right);
int ui_cmd_line_run(App* app, const char* text);
const char* ui_cmd_line_answer(void); // what the last command answered
int ui_cmd_line_drawn(void);          // frames the strip was drawn so far
void ui_command_repeat(App* app);
// The operator registry in the program (op_registry.h): the context of this App, and a line "id name=value ..." run
// from the interface (history, Repeat Last, the status bar on an error). source: 'm' menu / search, 'c' command line.
struct OpContext;
void ui_op_context(App* app, struct OpContext* c);
int ui_op_run(App* app, const char* line, char source); // OP_* (op_registry.h)
const char* ui_op_answer(void);                         // what the last one answered, or why it didn't run
void ui_action_run(App* app, int action, int editor); // a keymap action as if its key were pressed over that editor
void ui_action_feed(App* app); // every frame: the next action a script or the AI called by name (op_registry.h's queue)
void ui_menu_replay_later(const char* path);          // an item of a registered menu, run next frame outside every popup
// Menus as data (ui_menus.h, ui_menus_draw.c): the profile's menu bar and 3D view header. False when the profile has
// none (the caller draws the menus of always).
bool ui_menus_bar_draw(App* app);
bool ui_menus_header_draw(App* app);
void ui_vp_mode_menus(App* app); // the 3D view header's menus of the mode, after View (ui_view3d_menus.c)
int ui_menus_set_count(App* app); // the profile's menu sets
const char* ui_menus_set_name(App* app, int at);
void ui_menus_set_pick(App* app, int at);
int ui_menus_set_active(App* app); // the set the preferences name (0 when none)
struct JsonValue;
// Running an item of the profile's menus as its click does (an action or an item of a registered menu).
bool ui_menus_activate(App* app, const struct JsonValue* item);
// The in-app test: every item of the profile's menus points at something the program has (the number of the ones
// that don't; *total: the items looked at), and the item of a bar's menu by its action id or path.
int ui_menus_selftest(App* app, int* total);
void ui_outliner_last_rows(int* objects, int* collections, int* first_object); // what the Outliner listed last (ui.c)
int ui_menus_drawn(int header); // frames the profile's menu bar (0) or header menus (1) were drawn so far
const struct JsonValue* ui_menus_find_item(App* app, const char* menu_name, const char* what);
// Whether a keymap context (KmContext) works with the mouse over an editor (ED_*), in the 3D view's current mode.
bool ui_keymap_context_applies(const App* app, int ctx, int editor);
// The status bar's hints drawn last ("key label | key label..."), for the smoke test.
const char* ui_status_hints_text(void);
void ui_favorites_draw(App* app);  // the Q menu, F3 search and pending runs; once per frame (ui_draw)
void ui_favorites_open(App* app);  // Q
void ui_search_menu_open(App* app); // F3
// Space name of an editor for the favorites ("VIEW_3D:objectmode"); mode is the 3D viewport's (ObjectMode).
void ui_fav_space(const App* app, int editor, char* out, size_t cap);
void ui_favorites_prefs(App* app); // Preferences > Favorites: every list, reorder and remove

// Frame hooks (ui_input.c): number drags hold a hidden cursor in place, popups close with any button or when the mouse
// goes far, OS cursor shapes ImGui doesn't have.
typedef enum UiOsCursor { UI_OSCURSOR_NONE = 0, UI_OSCURSOR_CROSSHAIR } UiOsCursor;
void ui_input_new_frame(App* app); // right after igNewFrame
void ui_input_end_frame(App* app); // after ui_draw
void ui_gpencil_header(App* app, float sc);   // ui_gpencil.c: Draw Mode's tools in the 3D view's header
void ui_gpencil_viewport(App* app, ImDrawList* dl, bool active); // the circle, the warnings and the way into Draw Mode
void ui_gpencil_popups(App* app);          // Draw Mode's I, U and Y menus (app_gpencil_menu asks for them)
void ui_gpencil_context_menu(App* app);    // Draw Mode's right click, inside the view's context popup
void ui_gpencil_toolbar_items(App* app);   // Draw Mode's left toolbar (inside ui_toolbar_begin)
bool ui_gpencil_material_button(App* app, float w, float h); // the active color's swatch (opens the material menu)
void ui_gpencil_data_tab(App* app, Object* o); // Properties > Data: the layers and the Onion Skin
void ui_gpencil_material_panel(App* app, int material); // Properties > Material: a Grease Pencil material's colors
void ui_touchbar_draw(App* app);              // the touch bar (ui_touchbar.c), after ui_draw
float ui_touchbar_extent(const App* app);     // its thickness in pixels, 0 when off (ui_layout leaves it its strip)
int ui_touchbar_mods(void);                   // the modifiers the bar holds (GLFW_MOD_*)
void ui_input_shutdown(void);
void ui_request_os_cursor(int shape); // this frame
bool ui_number_drag_active(void);
// A modal of the 3D viewport owns the mouse this frame (input.c): Shift slows its motion (ui_drag.h, UiPrecision).
// The keyboard modals of the 2D editors (G in the Shader Editor, the Dope Sheet, the UV Editor) call it too; drags
// with the left button held need nothing.
void ui_precision_modal(void);
// Continuous grab (Preferences > Input, Blender's): a drag asks for it every frame it runs with its area (the 3D
// view's rectangle, the editor's window); reaching an edge the cursor comes back from the other side and the motion
// goes on (the virtual mouse of ui_input.c). ui_mouse_screen: where the cursor is on screen (draw cursors there: the
// mouse ImGui sees may be outside the area).
void ui_wrap_request(float x0, float y0, float x1, float y1);
void ui_wrap_request_window(void);
ImVec2_c ui_mouse_screen(void);

// Navigation of a 2D editor (ui_nav.c), Blender's View2D: the middle button (Alt+left with Emulate 3 Button Mouse)
// drags the view, Ctrl+middle drag zooms (when can_zoom); once started it goes on outside the canvas until the button
// goes up. Call every frame the editor is drawn, with whether the mouse is over its canvas; one UiNav2D per editor
// (static), the area being drawn owns the drag. Returns UI_NAV_PAN with the mouse motion in *dx, *dy (pixels: move
// the view's content with it), UI_NAV_ZOOM with this frame's factor in *zoom (> 1 zooms in) around (*ax, *ay), the
// press point, or UI_NAV_NONE. Windows that scroll (lists, the Outliner, the Properties) pan with the middle button on
// their own unless an editor navigated that frame (ui_nav_claim).
enum { UI_NAV_NONE = 0, UI_NAV_PAN, UI_NAV_ZOOM };
typedef struct UiNav2D {
    int mode, button, area;
    float x0, y0;
} UiNav2D;
int ui_nav2d(UiNav2D* n, bool hovered, bool can_zoom, float* dx, float* dy, float* zoom, float* ax, float* ay);
bool ui_nav2d_active(const UiNav2D* n); // a drag of this area runs (the editor ignores its other clicks)
void ui_nav_claim(void);                // this editor handles the middle button itself this frame
void ui_nav_end_frame(void);            // ui_input_end_frame: the middle drag scrolls the window under the mouse
int ui_current_editor(App* app); // editor of the area being drawn (ED_VIEW3D outside areas: the main menus)
// True when the last ui_prop_* call finished an edit (end of drag, Enter, toggle): time to push undo.
bool ui_prop_edited(void);
void ui_set_next_corners(ImDrawFlags corners); // rounding of the next icon or text button (joined button rows)
App* ui_app(void);
// A Blender-style dropdown button (dark, with a chevron) that opens popup_id. Returns true when open.
bool ui_dropdown_button(const char* id, IconId icon, const char* label, float w);
// A row of widgets centered in the window (editor headers), never left of the cursor: begin before the first widget,
// end after the last one. The width is measured on the previous frame, so a row that changes size (language, labels)
// settles one frame later.
typedef struct UiRow { float width, x0; } UiRow;
void ui_row_center_begin(UiRow* r);
void ui_row_center_end(UiRow* r);

// Search field at the top of a menu or popup (Blender's menu search): it takes the keyboard when the popup opens,
// so typing searches right away. Up/Down move the highlight, Enter picks it. Usage:
//   if (ui_search_begin(&s, hint)) { for each match: if (ui_search_item(&s, ...)) pick; } else { normal menu }
//   ui_search_end(&s);
typedef struct UiSearch {
    char query[64];
    int sel, count, shown;
    bool enter, scroll;
} UiSearch;
bool ui_search_begin(UiSearch* s, const char* hint); // true when there is a query (show results instead of the menu)
bool ui_search_item(UiSearch* s, IconId icon, const char* label, const char* detail); // true when picked
void ui_search_end(UiSearch* s);
bool ui_search_typing(void);

// Inline rename (Blender's double-click, F2): call right after a list row's item. A double-click on it (or start)
// opens a text field over the row (from x_offset, past the icon) with the name selected; Enter or a click elsewhere
// returns true with the new name in out, Esc cancels. ui_rename_start / ui_rename_field do the same for any key and
// place (the field must be drawn every frame while it is active).
bool ui_rename_item(const char* current, char* out, int cap, bool start, float x_offset);
void ui_rename_start(ImGuiID key, const char* current, float x, float y, float w);
bool ui_rename_field(ImGuiID key, char* out, int cap);
bool ui_rename_active(void); // a menu search has a query this frame (its Up/Down move through the results)
// Case and accent insensitive: every word of the query appears in the text ("princ vol" -> "Principled Volume").
bool ui_search_match(const char* text, const char* query);

// ---------------------------------------------------------------------------
// Areas (ui_screen.c) and the editors drawn in them (ui.c, node_editor.c)
// ---------------------------------------------------------------------------

void ui_screens_init(App* app);  // workspaces from the saved layout (userpref.ini), else Blender's defaults
void ui_reset_layout(App* app);  // back to the default areas of every workspace
void ui_tabs_to_prefs(App* app);   // the tabs into app->prefs (tabs, active tab)
void ui_tabs_from_prefs(App* app); // the tabs from app->prefs (the factory tabs when it has none)
void ui_layout_changed(App* app);  // the tabs or their areas changed: into the preferences (saved by app_prefs_tick)
void ui_draw_areas(App* app);    // every area of the workspace, the gaps between them and the area menus
int ui_current_area(void);       // id of the area being drawn
// CPU time spent drawing each editor type, summed over frames (TLENDER_FRAME_LOG prints and clears it).
extern double g_ui_area_ms[ED_COUNT];
extern double g_ui_dbg_ms[8]; // sections being measured (TLENDER_FRAME_LOG prints the nonzero ones)
// Window name unique to the area being drawn ("title###id<area>"): editors appear in several areas at once.
const char* ui_area_window(const char* title, const char* id);
// The editor type selector that starts every area header (also splits, maximizes and closes the area).
void ui_editor_button(App* app);
// Blender's editor type menu inside an open popup: columns General / Animation / Scripting / Data with titles, icons
// and the Shift+F-keys. Returns the editor clicked, -1.
int ui_editor_type_menu(int current);
IconId ui_editor_icon(int editor);
// What the mouse does to the areas now, for the status bar: 0 nothing, 1 over a corner, 2 dragging a corner (mode: 0
// split / join, 1 duplicate, 2 swap), 3 over a gap.
int ui_area_gesture(int* mode);
void ui_area_header(App* app, const char* title); // editor button + name: Outliner and Properties
// An editor's window: placed on its area (behind the floating windows), or a child filling the floating window being
// drawn. Always pair with ui_area_end().
bool ui_area_begin(const char* title, const char* id, float x, float y, float w, float h, ImGuiWindowFlags flags);
void ui_area_end(void);
// The 3D viewport's overlay panels (header, toolbar, shading buttons) at (x, y), sized to their content. Pair with
// ui_overlay_end().
bool ui_overlay_begin(const char* id, float x, float y, ImGuiWindowFlags flags);
void ui_overlay_end(void);
// Tool shelves (Blender 5.x's toolbar, ui_theme.c, layout in ui_toolbar_layout.c): rounded buttons with a gap, groups
// split by a thin divider, each shelf a translucent panel; shelves dock left to right with a gap, and one taller than
// the view scrolls with the wheel. Per view and frame: ui_toolbar_dock(x, top, bottom) first, then any number of
//     if (ui_toolbar_begin("my_tools", 1)) { ui_toolbar_button(...); ui_toolbar_group(); ... }  ui_toolbar_end();
// (always call ui_toolbar_end). ui_toolbar_dock_x() is the x right of the shelves drawn so far.
void ui_toolbar_dock(float x, float top, float bottom);
float ui_toolbar_dock_x(void);
bool ui_toolbar_begin(const char* id, int columns);
// A shelf whose groups (categories) go side by side in columns (ui_toolbar_layout.h): `inner` buttons per row inside a
// column, default_columns (0: TB_COLUMNS_DEFAULT) until the user drags a category by its grip to another place or
// column (saved in the preferences per shelf, "cols:<id>"; right click on a grip: 1-4 columns or the default). The
// buttons are placed from the previous frame's plan (a group new this frame shows on the next one).
bool ui_toolbar_begin_columns(const char* id, int inner, int default_columns);
void ui_toolbar_group(void); // the buttons after it are a new group (a divider, a new row)
// Names the current group (call right after ui_toolbar_begin* or ui_toolbar_group): a msgid, its key in the saved
// arrangement and the name on its grip. Unnamed groups are "g<index>".
void ui_toolbar_group_key(const char* key);
// The columns of a shelf (tests and the Preferences): move a group (by its key) into column col before pos, or into a
// new column at index col; the column and place of a group; how many columns; back to N columns (0: the default).
bool ui_toolbar_columns_move(const char* toolbar, const char* group_key, int col, int pos, bool new_col);
bool ui_toolbar_columns_group(const char* toolbar, const char* group_key, int* col, int* pos);
int ui_toolbar_columns_count(const char* toolbar);
void ui_toolbar_columns_reset(const char* toolbar, int columns);
bool ui_toolbar_columns_dragging(void); // a category is being dragged by its grip
bool ui_toolbar_columns_grip(const char* toolbar, const char* group_key, float* x, float* y); // screen center, last frame
// A button: active draws it selected; label (shown) and tip (the line under it) for the tooltip, with the shortcut of
// action (-1: none). flyout: the corner triangle; right click or holding it sets ui_toolbar_flyout() (open the
// group's tools then). True when clicked.
bool ui_toolbar_button(const char* id, IconId icon, bool active, const char* label, const char* tip, int action, bool flyout);
bool ui_toolbar_flyout(void);
// The next ui_toolbar_button gets a rich tooltip: its label, the category, the tip (what it does), how to use it and
// the shortcut (the modeling tools, edit_toolbar.h).
void ui_toolbar_next_rich(const char* category, const char* howto);
void ui_toolbar_end(void);
ImU32 ui_toolbar_item_color(int state); // 0 idle, 1 hovered, 2 active (also for buttons drawn like the toolbar's)
// The shelves seen while the app runs and their buttons (Preferences > Customize): keys are the buttons' label msgids.
// Hidden buttons ("t:<toolbar>/<key>" in Prefs.ui_hidden) take no slot; a user order (Prefs.ui_order) rearranges the
// buttons inside their groups.
typedef struct UiToolbarInfo {
    const char* id;
    int count;
    const char (*keys)[48];
    const char (*labels)[64];
    const IconId* icons;
    const int* groups;
} UiToolbarInfo;
int ui_toolbar_registry_count(void);
bool ui_toolbar_registry_get(int index, UiToolbarInfo* out);
// The buttons in a user order (groups in call order, listed keys first inside each): indices, returns the count.
int ui_toolbar_arranged(const char* toolbar, const char* order, const char keys[][48], const int* groups, int n, int* idx);
bool ui_toolbar_move_button(const char* toolbar, const char* key, int dir); // dir -1 / +1, inside its group
// The side panel (N) of an editor (ui_sidebar.c), the same in every editor: closed, a "+" handle on the right edge of the
// region (x0..x1, y0..y1: y0 under the header) that opens with a click or by dragging it in; open, the panel with a
// title, a close button, the content (scrolls) and Blender's vertical tabs on the right, resized by its left border.
// The editor keeps a SidePanelState per area. Usage (always call ui_sidebar_end):
//     if (ui_sidebar_begin("vp_side", &st, x0, y0, x1, y1, tabs, n, KM_SIDEBAR)) { switch (st.tab) {...} }
//     ui_sidebar_end();
typedef struct UiSidebarTab {
    int id;            // the editor's tab id (kept in SidePanelState.tab)
    const char* label; // translated
} UiSidebarTab;
bool ui_sidebar_begin(const char* id, SidePanelState* st, float x0, float y0, float x1, float y1, const UiSidebarTab* tabs, int n,
                      int toggle_action);
void ui_sidebar_end(void);
float ui_sidebar_covered(const SidePanelState* st, float region_w); // what it covers of the region's right side
bool ui_in_float(void);              // drawing a floating window's editor
ImDrawList* ui_area_draw_list(void); // where a 3D viewport draws: the background, or the floating window

// 3D viewport overlays of app->view (the area's view, swapped in by the caller): header, toolbar, manipulators,
// navigation gizmo and the Rendered image r. Only the active view shows the box selection and hover highlights.
void ui_draw_viewport(App* app, ViewportRender* r, bool active);
void ui_draw_timeline(App* app, float x, float y, float w, float h);
// The Marker menu of the animation editors (Blender's): add, move (area: the timeline's or the Dope Sheet's, -1: no
// move), delete, rename, Bind Camera to Markers (Ctrl+B) and unbind (ui_anim.c).
void ui_marker_menu(App* app, int area);
// The Animation Timeline (ED_ANIM_TIMELINE): the timeline with the animator's toolbar (ui_anim_timeline.c), a row of
// keys per animated target and the markers of the active character.
void ui_draw_anim_timeline(App* app, float x, float y, float w, float h);
void ui_animtl_toolbar(App* app);                  // ui_anim_timeline.c, under the timeline's header
// The animator's tools by stage (subchat AN-B, table in anim_ui.h; ui_anim_timeline.c): the rich tooltip of a tool of
// the table over the last item (what it does, how to use it, its stage, the shortcut; note: an extra line), the blend
// slider (bar: AnimBar of the bar drawing it), the sliders' HUD over a view (factor 1 = 100 %; half: a 0..100 % bar)
// with the number typed for an exact value, and the stage chip of the status bar (false: not drawn).
void ui_anim_tooltip(App* app, const char* id, const char* note);
void ui_animtl_blend_slider(App* app, int bar);
void ui_anim_hud(App* app, float vx, float vy, float vw, float vh, int stage, const char* title, const char* mode, float factor,
                 bool half);
void ui_anim_hud_type_keys(void); // reads the digits typed this frame into the typed value
const char* ui_anim_hud_typed(void);
void ui_anim_hud_typed_clear(void);
bool ui_anim_stage_status(App* app, float max_x);
// The animator's pie (ui_overlays.c): insert key, key type, interpolation, tangents, copy / paste pose, flip pose,
// select the other side; opened at (x, y) by its shortcut or the timeline's button. Returns false when nothing to show.
bool ui_anim_pie_open(App* app, float x, float y);
const char* ui_animtl_marker_character(App* app);  // NULL: every marker shown
void ui_playblast_window(App* app);                // Render / View > Playblast..., drawn once a frame by ui_draw
void ui_playblast_menu_item(App* app);             // the menu entry that opens it
void ui_draw_outliner(App* app, float x, float y, float w, float h);
void ui_draw_properties(App* app, float x, float y, float w, float h);
void ui_uv_menu_items(App* app); // the U menu's items (3D viewport and UV Editor)
int ui_uv_editor_test_move(App* app, Mesh* m, float du, float dv, bool confirm); // uv_editor.c: the modal Move, for the program's own test
// Animation editors (ui_anim.c): the timeline, the Dope Sheet (with the Action Editor), the Graph Editor, the
// animation layers and the character picker (with the pose library); and their pieces in other editors.
void ui_draw_dopesheet(App* app, float x, float y, float w, float h);
// Where a frame sits on the scrubbing ruler of the last timeline drawn (screen pixels); false before one was drawn.
bool ui_timeline_ruler_point(float frame, float* x, float* y);
void ui_draw_graph_editor(App* app, float x, float y, float w, float h);
void ui_draw_anim_layers(App* app, float x, float y, float w, float h);
void ui_draw_picker(App* app, float x, float y, float w, float h);
void ui_draw_manual(App* app, float x, float y, float w, float h); // ui_docs.c
// The manual's node reference (ui_docs_nodes.c): drawn inside the "node-reference" page; focus opens a node's entry
// (the pages "node:<key>"). The node editors report the node under the mouse every frame (F1 opens its entry).
void ui_docs_node_reference(App* app, float font);
void ui_docs_node_focus(const char* key);
void ui_docs_hover_node(const char* key);
const char* ui_docs_hovered_node(void);
void ui_key_menu_items(App* app);              // K: Insert Keyframe menu
void ui_bone_rig_panels(App* app, Armature* a, int bone, bool edit); // Bone tab: color, shape, locks, collections
void ui_bone_bbone_panel(App* app, Armature* a, int bone, bool edit); // Bone tab: Bendy Bones (ui_bbone.c)
void ui_bone_inheritance(App* app, Armature* a, Bone* b); // Bone tab: inheritance from the parent (ui_bone_relations.c)
void ui_mesh_cache_panel(App* app, Object* o); // Modifiers tab: the Mesh Sequence Cache panel, when there is one (ui_abc.c)
// Modeling (ui_modeling.c): the Weighted Normal menu entry (Object / context menu, below Shade Smooth), its modifier
// panel (Modifiers tab; added from the Normals group of the add-modifier menu), its Viewport Display checkbox; Face
// Strength (Edit Mode, Face menu); Select Loops (submenu); the UV Maps panel (Data tab).
void ui_wnormal_menu_item(App* app, bool enabled);
void ui_wnormal_panel(App* app, Object* o);
void ui_wnormal_display(App* app, Mesh* m);
void ui_face_strength_menu(App* app);
void ui_select_loops_menu(App* app);
void ui_uv_maps_panel(App* app, Mesh* m);
void ui_color_attrs_panel(App* app, Mesh* m); // Data tab: the color attributes (Vertex Paint)
void ui_shapekeys_panel(App* app, int object); // Data tab: Blender's Shape Keys panel (ui_shapekeys.c)
void ui_shapekeys_edit_menu(App* app);        // Edit Mode, Mesh > Shape Keys: Blend from Shape, Propagate to Shapes
// Hard surface (ui_hs.c): the Hard Surface workspace's toolbar, Adjust Last Operation, the tools' previews and menus
// (drawn by ui_draw_viewport), the snapping button of the 3D view's header, the Mesh / Edge / context menu entries.
void ui_hs_draw_viewport(App* app, ImDrawList* dl, float top, bool active);
// Sculpt Mode (ui_sculpt.c): its toolbar, the header's brush settings (inside the header window), the brush panel (N),
// the cursor and gestures, the 3D view header's menus (Sculpt, Mask, Face Sets), the context menu's items and the
// popups (A, W, Ctrl+Tab)
void ui_sculpt_toolbar(App* app); // its shelf, docked with ui_toolbar_*
void ui_sculpt_header(App* app);
void ui_sculpt_sidebar_body(App* app);  // the Sculpt tab of the side panel (N)
void ui_sculpt_viewport(App* app, ImDrawList* dl, bool active);
void ui_sculpt_main_menus(App* app);
// ui_mode_menus.c (plan item M7c): the header's Weights menu of Weight Paint, Select and Curves of Sculpt Curves.
void ui_weights_header_menu(App* app);
void ui_curves_sculpt_header_menus(App* app);
int ui_mode_menus_seen(int which); // frames the Weights (0) / Curves (1) menus were in the header (the program's own test)
void ui_sculpt_context_menu(App* app);
void ui_sculpt_popups(App* app);
// Texture Paint mode and the Texturing editors (ui_texpaint.c)
void ui_texpaint_toolbar(App* app);
void ui_texpaint_header(App* app);
void ui_texpaint_viewport(App* app, ImDrawList* dl, bool active);
void ui_texpaint_main_menus(App* app); // the 3D view header's Texturing menu
void ui_texpaint_dialogs(App* app);
void ui_texpaint_2d_draw(App* app, float x, float y, float w, float h);
void ui_texpaint_layers_draw(App* app, float x, float y, float w, float h);
// Lighting (ui_lighting.c): the Light Editor, the light's extra properties, the 3D view's tools and HUD, the Add menu's
// presets and rigs, the side panel's tab and the final render's Light Mixer
void ui_draw_lights_editor(App* app, float x, float y, float w, float h);
// Rigging (session A2): the face controls board (an editor), the rig panel and the face tools (the 3D view's sidebar
// tabs), the bone collections' rig panel option in Properties.
void ui_draw_face_controls(App* app, float x, float y, float w, float h);
// The Pose Library (ED_POSELIB, ui_poselib.c); poselib_pose_fits: a pose belongs to the character (its owner, or most of
// the bones it names)
void ui_draw_pose_library(App* app, float x, float y, float w, float h);
// The character's silhouette of a picker view, kept until the meshes move (ui_rig.c; the face board draws it too)
const struct PickerSil* ui_picker_silhouette(App* app, int obj, int view);
bool poselib_pose_fits(const struct Scene* s, const struct Action* act, int character);
void ui_rig_panel_body(App* app);
void ui_face_sidebar_body(App* app);
void ui_face_armature_panel(App* app, int obj, Armature* a);
void ui_rigpanel_collection_options(App* app, Armature* a, int coll);
void ui_face_viewport(App* app, ImDrawList* dl);
bool ui_autorig_module_tools(App* app, int obj, Armature* a, int module);
// The Sequencer (ui_sequencer.c) and the waveform band of the timeline / Dope Sheet (lip sync)
void ui_draw_sequencer(App* app, float x, float y, float w, float h);
// The Sequencer's Preview (ED_SEQ_PREVIEW): the edit's frame at the current frame (seq_render.h), at a proxy size
void ui_draw_seq_preview(App* app, float x, float y, float w, float h);
void ui_seq_preview_free(App* app); // its texture (end of the program)
// The Movie Clip Editor (clip_editor.c): the clip with its trackers, tracking and the camera solve
void clip_editor_draw(App* app, float x, float y, float w, float h);
void ui_draw_roto(App* app, float x, float y, float w, float h); // the Rotoscoping editor (ui_roto.c)
void ui_seq_waveform_band(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1, float f0, float f1);
void ui_light_extra_panel(App* app, Object* o);
void ui_object_lighting_panel(App* app, Object* o);
void ui_lighting_draw_viewport(App* app, ImDrawList* dl, float top, bool active);
void ui_lighting_add_menu_items(App* app);
void ui_lighting_sidebar_body(App* app);
void ui_lighting_render_mixer(App* app);
void ui_texpaint_props_draw(App* app, float x, float y, float w, float h);
void ui_texpaint_sidebar_body(App* app); // the 3D view's N panel in Texture Paint mode: tool and layer
void ui_texpaint_shelf_draw(App* app, float x, float y, float w, float h);
void ui_texpaint_release_imgui(App* app); // before the ImGui backend shuts down
// The Retopology workspace (ui_retopo.c): its tools bar, the Retopology panel, previews and hints.
void ui_retopo_draw_viewport(App* app, ImDrawList* dl, float top, bool active);
void ui_hs_header(App* app, float left, float y, ImGuiWindowFlags flags); // left: where the header ends (it stays right of it)
void ui_hs_mesh_menu(App* app);
void ui_hs_edge_menu_items(App* app);
void ui_hs_select_items(App* app); // Edit Mode's Select menu: More/Less, Linked, Similar, sharp edges, flat faces, checker
void ui_hs_similar_menu(App* app); // Select > Select Similar (Shift+G)
void ui_hs_vertex_items(App* app); // the Vertex menu (Ctrl+V) and the Face menu (Ctrl+F)
void ui_hs_face_items(App* app);
void ui_hs_context_items(App* app);
// The Edit Mode toolbar of a mesh (ui_meshtool.c): its slots in the 3D view's toolbar, the active tool's gizmo and its
// settings strip (at y, under the header).
void ui_mesh_toolbar_items(App* app); // inside the main shelf (ui_toolbar_begin): the Edit Mode bar by categories
// The Object Mode "Modelagem" group (booleans, drawn cut, quick modifiers, join) in the main shelf; shown by default in
// the modeling tabs (edit_toolbar_object_default), the View menu switches it per tab kind.
void ui_object_toolbar_items(App* app);
bool ui_object_model_tools_shown(App* app);
void ui_object_model_tools_set(App* app, bool shown);
struct EditToolEntry;
void ui_edit_toolbar_run(App* app, const struct EditToolEntry* e); // a tool of edit_toolbar.h, as its button does
void ui_mesh_tool_draw(App* app, ImDrawList* dl, bool active);
void ui_falloff_draw(App* app, ImDrawList* dl); // MR-D: the Edit Mode falloff and the click action center
void ui_mesh_tool_settings(App* app, float y);
void ui_bone_constraints_tab(App* app);        // Properties > Bone Constraints
void ui_armature_collections_panel(App* app, Armature* a); // Data tab of an armature
void ui_object_anim_panel(App* app, int object); // Object tab: action per layer, AnimGraph
// Rig primitives (ui_rig_props.c): custom properties (compact: values only, for the viewport sidebar), the purple
// driven fields (push before the widget, pop the returned count after) and the right-click menu of an animatable
// field (call after it; n components from channel ch0), the driver editor (the Graph Editor's Drivers mode) and the
// 3D viewport's sidebar (N).
void ui_custom_props_panel(App* app, int object, const char* bone, bool compact);
int ui_driven_push(App* app, int object, const char* bone, int ch0, int n, const char* prop);
void ui_channel_menu(App* app, const char* id, int object, const char* bone, int ch0, int n, const char* prop);
// Text typed in number fields (ui_expr.c): "#expr" in the field drawn just before makes a driver on its channel
// (ui_channel_menu calls this); end_frame tells when it was typed in a field that can't have one.
void ui_expr_channel(App* app, int object, const char* bone, int ch0, int n, const char* prop);
void ui_expr_end_frame(App* app);
// A "#expr" typed this frame into the widget just drawn (n components side by side): the expression and which
// component; it is no longer pending then. For the animatable fields (ui_animprop.c), like ui_expr_channel.
bool ui_expr_take(int n, char* expr, size_t cap, int* comp);
bool ui_expr_pending_here(void); // a "#expr" waits for the widget just drawn (not taken)
void ui_open_driver_editor(App* app, int driver);
void ui_draw_driver_editor(App* app, bool only_selected);
void ui_rig_sidebar_body(App* app);    // the Rig tab of the side panel (N)
void ui_retopo_sidebar_body(App* app); // the Retopo tab of the side panel (N)
void ui_object_constraints_tab(App* app);      // Properties > Object Constraints (ui_rig.c)
void ui_pose_menu_items(App* app);             // Pose menu: animation tools (copy / paste, breakdown, IK/FK...)
// Viewport overlays of the active view: motion paths, onion skin ghosts of armatures, pose slider amount.
void ui_draw_anim_overlays(App* app, ImDrawList* dl);
// What the animation overlays of the last draw showed (the app's internal test reads it): mesh ghosts and their
// triangles, and the points of the motion paths.
void ui_mesh_ghost_stats(int* ghosts, int* tris);
int ui_motion_path_points_drawn(void);
void ui_viewport_anim_popover(App* app);       // header popover: onion skin and motion paths settings
// Viewport shading, overlays and gizmos (ui_overlays.c): the header's buttons (right-aligned at the view's top right;
// returns their left edge), the Overlays, Gizmos and Shading popovers, the Z pie (once per frame from ui_draw), the
// overlays ImGui draws (statistics, origins) and the active object's gizmos (light size, camera lens; with
// the mouse on one, ui_object_gizmo_click starts its drag).
float ui_viewport_shading_header(App* app, float y, ImGuiWindowFlags flags);
void ui_overlays_popover(App* app);
void ui_gizmos_popover(App* app);
void ui_shading_popover(App* app);
void ui_shading_pie(App* app);
int ui_viewport_stats(App* app, ImDrawList* dl, float x, float top, int line, ImU32 col);
void ui_viewport_origins(App* app, ImDrawList* dl, const OverlayVis* vis);
void ui_object_gizmos(App* app, ImDrawList* dl, bool active);
// ui_camera.c: the camera's Properties panels, the camera view's overlays, its rows in the Overlays and Gizmos popovers
void ui_camera_properties(App* app, Object* o);
struct OverlayVis;
void ui_camera_view_overlay(App* app, ImDrawList* dl, const struct OverlayVis* vis);
void ui_camera_overlay_rows(App* app, View3D* v);
void ui_camera_gizmo_rows(App* app, View3D* v);
// X-axis symmetry (ui_mirror.c): the header's X mirror button (its right edge at `right`) for armatures in Edit or Pose
// Mode, the mirror items of the Armature and Pose menus, and the Mirror Animation dialog (requested from any menu, drawn
// once per frame by ui_draw; action -1: the active layer's).
void ui_viewport_mirror_button(App* app, float right, float y, ImGuiWindowFlags flags);
// Merging (ui_merge.c): the M menu (registered: Quick Favorites, F3), once per frame its popup, in the active 3D viewport
// the tools' marks and the Adjust Last Operation panel, and the Auto Merge button of the header (Edit Mode of a mesh).
void ui_merge_menu_items(App* app);
void ui_merge_draw(App* app);
// Collections (ui_collections.c): the M / Shift+M menu, the color tags, Add > Collection Instance

void ui_collections_draw(App* app);
bool ui_collection_color_menu(App* app, int c);
void ui_collection_instance_menu(App* app);
void ui_object_collections_panel(App* app, int object);
void ui_merge_viewport(App* app, ImDrawList* dl);
void ui_viewport_merge_button(App* app, float right, float y, ImGuiWindowFlags flags);
void ui_armature_mirror_menu_items(App* app);
void ui_pose_mirror_menu_items(App* app);
void ui_mirror_anim_request(App* app, int action);
void ui_mirror_anim_popup(App* app);
// File > Import / Export (ui_io.c): the two submenus (default and special formats) and the Blender import and export
// windows, drawn once per frame by ui_draw.
void ui_file_io_menus(App* app);
void ui_file_io_windows(App* app);
// Bone overlays and mesh picking (ui_pick.c): the viewport header popover (bones, bones over the mesh, Fade Geometry),
// the rig panel (Data tab of an armature) and the faces assigned by hand (Data tab of a mesh).
void ui_bone_overlays_popover(App* app);
void ui_mesh_pick_armature_panel(App* app, Armature* a);
// Rig performance (ui_rigperf.c): the profiler and Check Rig panels of an armature object, Weight Paint's Weights
// menu (Limit Total, Normalize All), the animator's options of the bone overlays popover (proxies, frozen deformation).
void ui_rig_perf_panels(App* app, int object);
void ui_weights_menu(App* app);
void ui_anim_perf_options(App* app);
void ui_mesh_pick_mesh_panel(App* app, int object);
// Auto-rig (ui_autorig.c): Add > Armature's single bone and meta-rigs (and their search entries), the Bone tab's Rig
// Module panel, the Data tab's Generate panel, the module chains and warnings of a meta-rig in Edit Mode, the
// sidebar's Rig tools (true when the posed armature is a generated rig: it replaces the plain property list) and the
// Generate item of the Object / Armature / Pose menus.
void ui_add_armature_menu(App* app);
void ui_add_armature_search(App* app, UiSearch* sr);
// Curves (ui_curve.c): Add > Curve, the curve Data tab, the Edit Mode menus and popups (V, X), Object > Convert.
void ui_curve_add_menu(App* app);
void ui_curve_add_search(App* app, UiSearch* sr);
void ui_curve_edit_menus(App* app);   // the 3D view header's Curve, Control Points and Segments (ui_vp_menu_begin)
void ui_curve_select_items(App* app); // the Select menu's Select Linked
void ui_curve_context_menu(App* app);
void ui_curve_popups(App* app);
void ui_convert_menu(App* app);
void ui_show_hide_menu(App* app);       // Show / Hide (H, Shift+H, Alt+H) of Object Mode or of Edit Mode (ui_isolate.c)
void ui_local_view_menu_item(App* app); // View > Local View (Numpad /)
void ui_curve_data_tab(App* app, Object* o);
// Hair (ui_hair.c): Add > Hair and its search, the data properties, the Sculpt Mode header and the brush circle
void ui_hair_add_menu(App* app);
void ui_hair_add_search(App* app, UiSearch* sr);
void ui_hair_data_tab(App* app, Object* o);
void ui_hair_header(App* app);
void ui_hair_viewport(App* app, ImDrawList* dl, bool active);
void ui_autorig_bone_panel(App* app, Armature* a, int bone, bool edit);
void ui_autorig_armature_panel(App* app, Armature* a);
void ui_autorig_viewport(App* app, ImDrawList* dl);
bool ui_autorig_sidebar(App* app, int object, Armature* a);
bool ui_autorig_sidebar_ex(App* app, int object, Armature* a, bool collections); // without the collections panel (the rig panel has them)
void ui_autorig_menu_items(App* app);
// AnimGraph editor (animgraph_editor.c): the graph of the active object (or the chosen one), state machines,
// parameters and the live preview.
void animgraph_editor_draw(App* app, float x, float y, float w, float h);
// UV Editor (uv_editor.c): the edited mesh's UVs over the image, selection, G/R/S, pins and the UV tools.
void uv_editor_draw(App* app, float x, float y, float w, float h);
// Image Editor (image_editor.c, Blender's Image Editor in View mode): any image of the scene's list, zoom and pan,
// channels, size and the pixel under the mouse.
void image_editor_draw(App* app, float x, float y, float w, float h);
// Shows an image of the scene's list (its path) in the Image Editors of this tab and the floating ones; with none, a
// floating Image Editor opens with it (the Mocap tab's video beside the animation, for the polish).
void image_editor_show_path(App* app, const char* path);

// Image selector (ui_image.c, Blender's template_ID for images): the list button (search, thumbnails), the image's
// name (renames it), New, Open and X (when unlink). Returns a UiImageEvent with the library index in *index (-1 for
// UIIMG_CLEARED); the caller puts the image where it goes and pushes the undo step (ui_image_event_label).
typedef enum UiImageEvent { UIIMG_NONE = 0, UIIMG_PICKED, UIIMG_NEW, UIIMG_OPENED, UIIMG_CLEARED } UiImageEvent;
int ui_image_template(App* app, const char* id, const char* path, float width, bool unlink, int* index);
const char* ui_image_event_label(int ev); // msgid
// Pieces of it: the list (inside a popup; returns the picked index, -1), the file dialog (adds the file to the
// list; returns its index, -1) and the New Image dialog (ui_image_new_begin before opening the popup; returns the new
// image's index the frame it is made, -1).
int ui_image_browse(App* app, const char* current);
int ui_image_open_dialog(App* app, const char* start);
void ui_image_new_begin(void);
int ui_image_new_popup(App* app, const char* popup);
// The image of an object's active material (viewtex_material_image: the active Image Texture node, else the first
// with an image); NULL.
const char* ui_image_object_image(App* app, const Object* o);
// Puts image `index` in the Image Texture node of the object's active material (the active node if it is one, else
// the first; Blender's ED_object_assign_active_image), with an undo step. False (and a status) when there is none.
bool ui_image_assign_to_object(App* app, const Object* o, int index);

// ---------------------------------------------------------------------------
// Preferences window (ui_prefs.c)
// ---------------------------------------------------------------------------

void ui_draw_preferences(App* app);
void ui_prefs_defaults_menu(App* app); // File > Defaults: save / revert the preferences, user defaults, factory settings
void ui_prefs_popups(App* app);        // the Load Factory Settings confirmation
void ui_prefs_theme_section(App* app);     // Preferences > Theme (ui_theme_editor.c)
void ui_prefs_ai_section(App* app);        // Preferences > AI: the MCP server for AI clients (ui_mcp.c)
void ui_prefs_mocap_section(App* app);     // Preferences > AI > Mocap: RGB MoCap's installation, the models (ui_mocap_manager.c)
void ui_mocap_models_panel(App* app);      // Preferences > AI: the video mocap's models (ui_mocap_models.c)
void ui_matte_models_panel(App* app);      // Preferences > AI: the key's matting models (ui_mocap_models.c)
void ui_prefs_customize_section(App* app); // Preferences > Customize: interface presets, hidden items, shelves, tabs
void app_ui_profile_switch(App* app, int preset); // the selector: leaves the profile as the user had it, enters the other
void app_ui_profile_reset(App* app);              // the current profile as the program's again
float ui_profile_selector_width(App* app);        // the selector at the right end of the main menu bar
void ui_profile_selector_draw(App* app, float width);
void ui_prefs_open_customize(App* app);           // Preferences on the Customize section
void ui_prefs_open_ai(App* app);                  // Preferences on the AI section (the mocap engine)
void ui_prefs_open_animation(App* app);           // Preferences on the Animation section (the pose and motion switch)
// The window's strips of the interface profile (ui_strips.h, ui_strips_draw.c)
void ui_strips_bars(const App* app, float* menu_bar, float* status_bar); // the thickness of the two fixed strips
void ui_strips_reserve(App* app, float* x, float* y, float* w, float* h); // from ui_layout: the space they take
int ui_strips_count(App* app);                      // the profile's strips in use
void ui_strips_set_collapsed(App* app, int index, bool collapsed);
void ui_strips_reset_sizes(App* app);               // the strips' own thickness again
// The tool box strip of the profile (MI11): where the 3D view's toolbar goes instead of over the view. True when the
// strip is there and open: the x and the top / bottom to dock the toolbar at, and how many columns fit in it.
bool ui_strips_tool_box(const App* app, float* x, float* top, float* bottom, int* columns);
void ui_strips_tool_box_drawn(void);
int ui_strips_tool_box_frames(void);    // frames the toolbar was drawn in the strip so far (the in-app test looks)
float ui_toolbar_width(int columns);     // a shelf's width with that many columns of buttons
int ui_toolbar_columns_in(float width);  // the columns that fit in a width (1 to 4)
int ui_toolbar_count(const char* id);    // the buttons a shelf listed the last time it was drawn
// The Time Slider and the Range Slider strips (ui_time_slider.c, time_slider.h), drawn in the strip's window up to the
// x `right`; the interval picked in the Time Slider and what its drags do (the in-app test calls them).
void ui_time_slider_draw(App* app, float right);
void ui_range_slider_draw(App* app, float right);
int ui_time_slider_drawn(int range_slider);              // frames each strip was drawn so far
bool ui_time_slider_range(float* f0, float* f1);          // the interval, false when there is none
int ui_time_slider_pick(App* app, float f0, float f1);    // picks the interval: the keys in it (how many)
bool ui_time_slider_move(App* app, float delta);          // its keys and the interval, delta frames along
bool ui_time_slider_scale(App* app, bool left_edge, float new_edge); // an end to new_edge, the keys scaled with it
void ui_transport_buttons(App* app);                      // start, previous key, play, next key, end (ui_anim.c)
// The Channel Box strip with the Layer Editor (ui_channel_box.c, channel_box.h), drawn in the strip's window. The
// others are what its widgets do, for the in-app test: the channels selected in it (1 << CbChannel), a value typed
// for every selected object, the virtual slider over the selected channels, the key on them, a new layer.
void ui_channel_box_draw(App* app, float width, float height);
int ui_channel_box_drawn(void);
unsigned ui_channel_box_selection(void);
void ui_channel_box_select(unsigned ch_mask);
int ui_channel_box_set(App* app, int ch, float value);
int ui_channel_box_slide(App* app, float amount);
int ui_channel_box_key(App* app);
int ui_channel_box_key_selected(App* app); // Maya's Key Selected: only with channels selected in the box
int ui_channel_box_delete_anim(App* app);  // the animation of the selected channels removed
int ui_layer_editor_new(App* app);
// Marking menus (ui_marking_menu.c, marking_menu.h). begin: the button went down over the 3D view (true when a marking
// menu of the profile took it); draw: every frame. The others are for the in-app test: the menu of the moment, a
// stroke run on a menu as the quick gesture does, how many items ran so far.
bool ui_marking_menu_begin(App* app, int button, float x, float y);
void ui_marking_menu_draw(App* app);
bool ui_marking_menu_active(void);
const struct JsonValue* ui_marking_menu_for(App* app, int button, unsigned mods);
bool ui_marking_menu_stroke(App* app, const struct JsonValue* menu, const float (*points)[2], int count);
int ui_marking_menu_runs(void);
// The Status Line strip (ui_status_line.c), drawn in the strip's window up to the x `right`. Its buttons are a table:
// how many, what each one is (0 action, 1 selection mask, 2 snapping on / off, 3 a snap element, 4 a gap) with its
// value (KmAction, ObjectType, SnapElement), and pressing one as a click does.
void ui_status_line_draw(App* app, float right);
int ui_status_line_drawn(void);
int ui_status_line_buttons(void);
int ui_status_line_button_kind(int index);
int ui_status_line_button_value(int index);
bool ui_status_line_press(App* app, int index);
bool ui_strips_shows(int kind); // a strip of that kind (ui_strips.h) is open in the window now
// The Shelf strip (ui_shelf.c): tabs of buttons from the profile and the user's Custom tab. The others are what its
// widgets do, for the in-app test.
struct Strip;
void ui_shelf_draw(App* app, const struct Strip* s, float right);
int ui_shelf_drawn(void);
int ui_shelf_tab_count(const struct Strip* s);
const char* ui_shelf_tab_name(const struct Strip* s, int tab);
const struct JsonValue* ui_shelf_tab_items(const struct Strip* s, int tab);
int ui_shelf_tab_active(App* app, const struct Strip* s);
void ui_shelf_tab_pick(App* app, const struct Strip* s, int tab);
bool ui_shelf_run(App* app, const struct JsonValue* item);          // a button of a profile's tab
int ui_shelf_custom_count(App* app);
bool ui_shelf_custom_add(App* app, char kind, const char* data);    // what a drop from the F3 search does
bool ui_shelf_custom_run(App* app, int nth);
bool ui_shelf_custom_remove(App* app, int nth);
const struct Strip* ui_strips_find(int kind);                        // the first strip of that kind in the window, NULL
// The quick setup window (ui_setup.c, setup_wizard.h; ui_setup_open is in app_update.h). The others are what its
// buttons do, for the in-app test.
struct SetupWizard;
void ui_setup_draw(App* app);
void ui_test_log_menu(App* app);           // Help > Test Record (test_log.h): on / off, a task, the folder
void ui_test_log_set(App* app, bool on);   // the record on (the default file) or off, kept in the preferences
void ui_test_log_task(App* app);           // begins a task, or ends the one that is open
void ui_shortcut_sheet_save(App* app);                       // Help > Shortcut Sheet: asks where and writes the PDF
bool ui_shortcut_sheet_write(App* app, const char* path);    // the keymap in use as an A4 PDF (shortcut_sheet.h)
const struct SetupWizard* ui_setup_state(void);
void ui_setup_choose(App* app, int program); // Continue: the program's profile goes on and the tour begins
void ui_setup_skip(App* app);                // Skip / Close: nothing changes
bool ui_setup_next(App* app);                // Next; past the last step the window closes (false)
void ui_setup_step_text(App* app, int step, char* out, size_t cap);
void ui_strips_prefs(App* app);                     // Preferences > Customize: the list of the profile's strips
void ui_strips_draw(App* app);
bool ui_strips_help_shown(void);                    // a help strip is on screen (the status bar leaves the hints to it)
void ui_status_hints_draw(App* app, float max_x);   // the hints of the mouse and keys at the cursor, up to max_x
void ui_custom_popups(App* app);           // every frame: the eyedropper, the preset confirmation, the edit banner
void app_ui_preset_apply(App* app, int preset, int parts); // an interface preset (interface_preset.h), asks to keep it

// Output properties, Color Management and the render window's Save As (ui_output.c)
void ui_color_management(App* app, RenderSettings* r, bool compact);
// Render > Motion Blur (ui_motion.c) and Blender's shutter curve presets (0..5: Smooth, Sphere, Root, Sharp, Linear, Max).
void ui_motion_blur_panel(App* app, RenderSettings* r);
void ui_motion_curve_preset(float* curve, int preset);
void ui_realtime_panel(App* app); // Render properties of the Real-Time engine (ui_realtime.c)
// Volumetrics (ui_volumetrics.c; R2): World > Volumetric Fog, Light > Volumetric Light, the Real-Time engine's section
void ui_world_fog_panel(App* app);
void ui_light_volumetric_panel(App* app, Object* o);
void ui_realtime_volumetrics(App* app);
void ui_dlss_panel(App* app);     // Render properties > NVIDIA DLSS of the scene's engine (ui_dlss.c)
bool ui_image_format_settings(App* app, OutputSettings* o, bool allow_video);
void ui_output_tab(App* app);
// What Render Animation will write (how many frames, where), with the "Record a video" button (ui_output.c)
void ui_render_plan(App* app);
void ui_render_save_window(App* app); // drawn every frame (opens with app->render_save_open)

// Modifiers (ui_modifiers.c): the stack of the Modifiers tab, adding a type (the Add Modifier menu), Object > Boolean
// and the drawn cut's overlay.
void ui_modifiers_stack(App* app, Object* o);
void ui_modifier_add(App* app, int type);
void ui_boolean_menu(App* app);
void ui_boxcut_overlay(App* app, ImDrawList* dl);

// Particles and physics (ui_particles.c): Properties > Particles and > Physics, and the Add menu's force fields and
// particle effects.
void ui_particles_tab(App* app);
void ui_physics_tab(App* app);
void ui_force_field_add_menu(App* app);
void ui_particles_add_menu(App* app);
void ui_physics_add_search(App* app, UiSearch* sr);
// The simulations (ui_sim.c, app_sim.h): Physics tab buttons and panels, Add > Simulation, Object > Quick Effects,
// the timeline cache bar (returns the height it used above y_bottom).
void ui_sim_physics_buttons(App* app);
void ui_sim_physics_panels(App* app);
bool ui_sim_has_presets(void);
void ui_sim_add_menu(App* app);
void ui_sim_add_search(App* app, UiSearch* sr);
void ui_sim_quick_effects_menu(App* app);
// Rigid bodies (ui_rigidbody.c): Object > Rigid Body and the collision shape / contact overlays.
void ui_rigidbody_register(void);
void ui_rigidbody_object_menu(App* app);
void ui_rigidbody_viewport(App* app, View3D* v, ImDrawList* dl);
float ui_sim_timeline_cache(App* app, ImDrawList* dl, float x0, float x1, float f0, float ppf, float y_bottom);

// Movies, image sequences and reference images (ui_video.c)
void ui_video_add_menu(App* app);                // Add > Image: Reference..., Background...
void ui_video_add_search(App* app, UiSearch* sr);
bool ui_image_user(App* app, ImageUser* u, const char* path, int kind, bool* edited); // Frames, Start, Offset, Cyclic...
bool ui_image_source_combo(App* app, int index); // Source: Single Image, Image Sequence, Movie, UDIM Tiles
void ui_image_frames(App* app, int index);       // an animated image's frames (its nodes' ImageUser)
void ui_image_empty_panel(App* app, Object* o);  // Data tab of an empty: Display As, the image and its settings
void ui_camera_bg_panel(App* app, Object* o);    // Data tab of a camera: Background Images

// Pose by dragging (ui_pose_drag.c; plan item AM5), optional: with Preferences > Animation > Pose and motion off, or
// the tool not turned on in its tab of the side panel, none of these draws, takes the mouse or changes anything.
struct PoseDrag;
bool ui_posedrag_available(App* app);           // the pose tools are on and an armature is in Pose Mode
bool ui_posedrag_switch(void);                  // the tool's own switch (the checkbox of its tab)
void ui_posedrag_set_on(App* app, bool on);
bool ui_posedrag_on(App* app);                  // the tool is acting: switched on, Pose Mode, a character definition on the rig
struct PoseDrag* ui_posedrag_state(void);       // its pins and options (pose_drag.h)
bool ui_posedrag_prepare(App* app);             // Analyze Rig + the human limits and masses, when the rig has none
bool ui_posedrag_input(App* app, float mx, float my, bool hover, bool keys_ok); // input.c: the mouse on the handles
void ui_posedrag_viewport(App* app, ImDrawList* dl);
void ui_posedrag_sidebar_body(App* app);
bool ui_posedrag_handle_world(App* app, int handle, vec3* out);
// The actions, each one undo step (and keys with Auto Key): a whole drag of a handle to target (armature space; with
// rot it turns in place), pins, mirror, reset of a region (kind 2: the last keyframe before this frame), fingers.
bool ui_posedrag_drag(App* app, int handle, vec3 target, const float rot[4]);
bool ui_posedrag_pin(App* app, int handle, int on); // on: 1 pin, 0 free, -1 toggle
int ui_posedrag_pin_feet(App* app);
void ui_posedrag_unpin_all(App* app);
int ui_posedrag_mirror(App* app, int mode);
int ui_posedrag_reset(App* app, int region, int kind);
int ui_posedrag_fingers(App* app, int side, int preset, float weight);
void ui_posedrag_set_color_fn(void (*fn)(App*, const Armature*, int handle, ImU32* fill));
// The output on a control rig (plan item AM6; pose_rigout.h): the options, the limbs in IK put in FK keeping the pose.
struct PoseRig;
void ui_posedrag_rig_options(bool** respect_ik, bool** bake_bones);
int ui_posedrag_limbs_to_fk(App* app);
const struct PoseRig* ui_posedrag_rig(App* app); // what the last write on the rig did (NULL: a plain skeleton)
// The rig's controls and the character picker (plan item AM31): Alt + click on a picker button pins its handle, the
// pinned buttons are marked, the rig panel has the tool's switch, the handles take the rig's colors.
bool ui_posedrag_handle_color(App* app, int handle, unsigned* rgba);
int ui_posedrag_handle_of_bone(App* app, const Armature* a, int bone);
bool ui_posedrag_picker_click(App* app, Armature* a, int bone);
bool ui_posedrag_picker_click_button(App* app, Armature* a, const PickerButton* button);
bool ui_posedrag_picker_pinned(App* app, const Armature* a, int bone);
void ui_posedrag_rig_panel(App* app);
int ui_posedrag_rig_panel_drawn(void);
// The tool in the interface modes (ui_pose_modes.c; plan item AM30): entries added where each profile keeps its
// tools, drawn only while the pose tools are on and an armature is in Pose Mode.
bool ui_posedrag_toggle(App* app);                 // the switch as one action (prepares the rig when it has no map)
void ui_posedrag_toolbar_items(App* app);          // the 3D view's toolbar (Maya's Tool Box shows the same)
void ui_posedrag_shelf_items(App* app, const char* tab, bool first, float gap); // the Shelf's Animation tab
void ui_posedrag_menu_items(App* app);             // the Pose menu
void ui_posedrag_channel_box(App* app, float width); // the Channel Box: the handle's channels
int ui_posedrag_active_handle(void);
void ui_posedrag_set_active_handle(int handle);
bool ui_posedrag_handle_action(App* app, int handle, int action); // 0 pin, 1 mirror, 2 reset region, 3 pin feet, 4 release all
void ui_posedrag_handle_menu_open(int handle);     // right click on a handle
void ui_posedrag_handle_menu_draw(App* app);
void ui_posedrag_mode_counts(int* toolbar, int* shelf, int* channel, int* menu, int* popup);
// The Maya mode's data items in the Object menu (ui_object_history.c, F2-11 part B): MI31 pivots
void ui_vp_pivot_submenu(App* app, bool any);      // Object > Pivot
void ui_vp_pivot_items(App* app, bool any);
int ui_vp_pivot_menu_drawn(void);
// MI29 construction history (ui_object_history.c)
void ui_vp_history_submenu(App* app);              // Object > Construction History
void ui_history_draw(App* app);                    // its window (app->show_history)
int ui_history_window_drawn(void);
// The Maya mode, block F2-11 part A (plan items MI7a, MI13, MI18, MI19)
IconId ui_shelf_item_icon(App* app, const struct Strip* s, const struct JsonValue* item); // the drawing of a Shelf button (MI7a)
float ui_shelf_row_height(App* app, const struct Strip* s);
int ui_shelf_icon_buttons(void);
// The Attribute Editor of the Maya profile (ui_attr_editor.c, attr_editor.h; MI13): drawn in a Properties area instead of
// its tabs (false: the area shows the Tlender tabs); the others are what its buttons do, for the in-app test.
struct AeNode;
void ui_properties_body(App* app, const char* code); // "object", "data", "material": a Properties tab's body (ui.c)
void ui_modifier_one(App* app, int index);           // one modifier's panel (ui_modifiers.c)
bool ui_attr_editor_draw(App* app, int area);
void ui_attr_editor_back_button(App* app, int area);
bool ui_attr_editor_pick(App* app, int area, int kind, int index); // area -1: every one
void ui_attr_editor_classic(int area, bool on);
bool ui_attr_editor_is_classic(int area);
int ui_attr_editor_drawn(int kind);
int ui_attr_editor_nodes(App* app, struct AeNode* out, int cap);
// The Hotbox of the Maya profile (ui_hotbox.c, hotbox.h; MI18): opened by the tap x hold key, closed when it is let go
// (running the menu item under the mouse). The others are for the in-app test.
bool ui_marking_menu_open(App* app, const struct JsonValue* menu, int button, float x, float y);
bool ui_marking_menu_open_key(App* app, const struct JsonValue* menu, int key, float x, float y); // held key (0: a tap)
// The modeling pie of a mesh's Edit Mode (KM_MESH_PIE, Shift+Q; ui_meshtool.c): the select modes, Merge, Dissolve,
// Normals, Separate. key: the ImGuiKey held (0: opens waiting for a tap). False outside a mesh's Edit Mode.
bool ui_mesh_pie_open(App* app, float x, float y, int key);
const struct JsonValue* ui_mesh_pie_menu(void);
void ui_hotbox_open(App* app, int key);   // key: the ImGuiKey held (0: stays until a click or Esc)
void ui_hotbox_draw(App* app);
bool ui_hotbox_active(void);
void ui_hotbox_close(App* app, bool run); // what letting the key go does (run: the item under the mouse)
int ui_hotbox_rows(App* app, int* menus); // the rows drawn the last frame, and their menus
bool ui_hotbox_zone_press(App* app, float x, float y); // what the left button does in a zone
int ui_hotbox_runs(void);
const char* ui_menus_label(const struct JsonValue* menu);        // a profile menu's name (ui_menus_draw.c)
bool ui_menus_shows(App* app, const struct JsonValue* menu);      // it shows in the current mode
void ui_menus_content(App* app, const struct JsonValue* menu);    // its items, inside an open menu
bool ui_hotbox_menu_rect(const char* name, float* r); // a row's menu by its name: x0, y0, x1, y1 (the in-app test)
// The Hypershade of the Maya profile (ui_hypershade.c, op_material.c; MI19): the Shader Editor area, with a materials
// browser on its left when the profile asks. The others are what its buttons and its marking menu do (the in-app test).
void ui_shader_area(App* app, float x, float y, float w, float h);
int ui_hypershade_create(App* app, const char* type);           // "standard", "lambert", "blinn", "phong": the new index
int ui_hypershade_run(App* app, const char* op, int material);   // "material.assign"... on a material: OP_*
const struct JsonValue* ui_hypershade_menu(App* app, int material); // a material's marking menu (data)
bool ui_hypershade_marking(App* app, int material, float x, float y);
int ui_hypershade_drawn(void);
int ui_hypershade_swatches(void);
int ui_hypershade_selected(void);
