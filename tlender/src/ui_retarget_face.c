// The Face part of the Retarget window (onda RG 3; PC and Mobile). The work is retarget_face.c; here the state the
// window and the job share, the preview's face, the test and the drawing.
//
//   Source of the face (a .txt / .csv, the Mocap tab's tracking, a mesh with ARKit keys) -> the target's face (its
//   shape keys of any name, its bones or controls, or both). The 52 expressions in groups (eyes, brows, mouth, jaw,
//   cheeks, nose, tongue), each with its state (green linked, yellow suggested, grey without a target); a click on one
//   and then on a shape key (a list with a search) or a bone (a list, or a click in the 3D view) links them; each link
//   has its from / to, its channel (rotation or location, X / Y / Z, the armature's axes or the bone's own) and its
//   curve. "Test" moves that expression alone on the character; mirror left / right; "Map automatically".
//   The modular face (20/11/2026): the character's own expressions ("New expression", in groups, renamed, removed),
//   what feeds each from the source ("Comes from": ARKit values with a weight and a curve, many to many), a preset
//   (the studio characters' Portuguese keys) and the keys a face panel's slider drives (linked through the slider).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "face_rig.h"
#include "platform.h"
#include "retarget_face.h"
#include "retarget_job.h"
#include "rig.h"
#include "ui.h"

static struct {
    bool init;
    RtFace face;
    int expr;           // the selected expression (-1: none)
    int entry;          // the selected link of it (index into the map, -1)
    char filter[64];
    int add_kind;       // 0 a shape key, 1 a bone
    float test;         // "Test": the selected expression at this value (0: off)
    bool picking;       // a bone is being picked in the 3D view
    int seen_active;
    bool live;          // the face posed by itself (no body preview: a face alone)
    int live_frame;
    char auto_src[1024]; // the file the source took by itself (an RGB MoCap FBX's face beside it)
    int route;          // the selected route of it (index into the map, -1)
    char new_name[48], new_group[48]; // "New expression"
    char rename[48];    // the selected own expression's name being edited
    int rename_of;
    int preset;
} g_fc = { .expr = -1, .entry = -1, .seen_active = -1, .live_frame = -1000000, .route = -1, .rename_of = -1 };

static bool touch_ui(App* app) { return platform_touch_screen() || app->prefs.touch_size > 1.15f; }

RtFace* ui_retarget_face(App* app) {
    (void)app;
    if (!g_fc.init) {
        rtface_init(&g_fc.face);
        g_fc.init = true;
    }
    return &g_fc.face;
}

int ui_retarget_face_selected(void) { return g_fc.expr; }
void ui_retarget_face_select(int expr) {
    g_fc.expr = expr >= 0 && expr < MRT_EXPR_TOTAL ? expr : -1;
    g_fc.entry = g_fc.route = -1;
    g_fc.test = 0.0f;
    g_fc.rename_of = -1;
}

static void repose(App* app);

// --- Live: the preview's face, the face alone, the test -------------------------------------------------------------------

// The body preview posed the target: the face goes on it (or the test)
void ui_retarget_face_preview_pose(App* app) {
    RtFace* f = ui_retarget_face(app);
    Scene* s = &app->scene;
    if (g_fc.test > 0.0f && g_fc.expr >= 0) rtface_test(f, s, g_fc.expr, g_fc.test);
    else if (f->on && rtface_has_source(f) && f->dst >= 0) rtface_pose_frame(f, s, s->frame_current);
    app->eval_pending = true; // the rig's constraints (a face control drives its bones) and the skin, before the draw
}

// The target's face as it was (the preview ended)
void ui_retarget_face_preview_stop(App* app) {
    RtFace* f = ui_retarget_face(app);
    rtface_restore(f, &app->scene);
    g_fc.live = false;
    app->eval_pending = true;
}

bool ui_retarget_face_live_on(void) { return g_fc.live; }
bool ui_retarget_face_ready(App* app) { return rtface_ready(ui_retarget_face(app), &app->scene); }

// The face alone on the character, following the timeline (no body: a face file onto a face)
bool ui_retarget_face_live(App* app, bool on) {
    RtFace* f = ui_retarget_face(app);
    if (!on) {
        if (g_fc.live) rtface_restore(f, &app->scene);
        g_fc.live = false;
        app->eval_pending = true;
        return true;
    }
    if (!rtface_ready(f, &app->scene)) return false;
    g_fc.live = true;
    g_fc.live_frame = app->scene.frame_current - 2;
    return true;
}

// Every frame: the face alone follows the timeline; the test holds without a preview
void ui_retarget_face_tick(App* app) {
    if (!g_fc.init) return;
    RtFace* f = &g_fc.face;
    Scene* s = &app->scene;
    if (f->dst >= s->object_count || (f->src_kind == RTF_SRC_MESH && f->src_mesh >= s->object_count)) { // objects gone (undo)
        g_fc.live = false;
        if (f->dst >= s->object_count) rtface_set_target(f, s, -1, false);
        if (f->src_mesh >= s->object_count) rtface_clear_source(f);
        return;
    }
    if (ui_retarget_preview_on()) return; // the body preview poses the face with it
    if (g_fc.live && g_fc.live_frame != s->frame_current) {
        g_fc.live_frame = s->frame_current;
        if (g_fc.test > 0.0f && g_fc.expr >= 0) rtface_test(f, s, g_fc.expr, g_fc.test);
        else rtface_pose_frame(f, s, s->frame_current);
        app->eval_pending = true;
    }
}

// The map or the test changed: the character shows it now
static void repose(App* app) {
    RtFace* f = ui_retarget_face(app);
    Scene* s = &app->scene;
    rtface_dirty(f);
    if (ui_retarget_preview_on()) ui_retarget_face_preview_pose(app);
    else if (g_fc.live) g_fc.live_frame = s->frame_current - 2;
    else if (g_fc.test > 0.0f && g_fc.expr >= 0) rtface_test(f, s, g_fc.expr, g_fc.test);
    else if (f->snap) rtface_restore(f, s);
    app->eval_pending = true;
}

void ui_retarget_face_test(App* app, float v) {
    g_fc.test = v > 0.0f ? (v > 1.0f ? 1.0f : v) : 0.0f;
    RtFace* f = ui_retarget_face(app);
    if (g_fc.test > 0.0f && g_fc.expr >= 0) {
        if (!ui_retarget_preview_on() && !g_fc.live) rtface_test(f, &app->scene, g_fc.expr, g_fc.test), app->eval_pending = true;
        else repose(app);
    } else repose(app);
}

// --- The sides ------------------------------------------------------------------------------------------------------------

static void face_status(App* app) {
    RtFace* f = ui_retarget_face(app);
    int c[RTF_EXPR_STATE_COUNT];
    rtface_counts(f, &app->scene, c);
    app_set_status(app, TR("Rosto: %d expressões ligadas, %d sugeridas, %d sem alvo"), c[RTF_EXPR_OK], c[RTF_EXPR_SUGGESTED], c[RTF_EXPR_NONE]);
}

// The job's target changed: the face is that character's, its map made automatically
void ui_retarget_face_target_changed(App* app, int object) {
    RtFace* f = ui_retarget_face(app);
    if (g_fc.live || f->snap) rtface_restore(f, &app->scene);
    g_fc.live = false;
    g_fc.test = 0.0f;
    // the same character again (the window opened again): its map stays (its own expressions, the preset, the links
    // made by hand); another character: made automatically (a profile that fits it comes after)
    bool same = object >= 0 && object == f->dst;
    bool had = rtface_set_target(f, &app->scene, object, same);
    if (had && rtface_has_source(f)) f->on = true;
}

bool ui_retarget_face_set_target(App* app, int object) {
    ui_retarget_face_target_changed(app, object);
    return ui_retarget_face(app)->dst >= 0;
}

bool ui_retarget_face_set_source_file(App* app, const char* path) {
    RtFace* f = ui_retarget_face(app);
    char err[256] = "";
    if (f->snap) rtface_restore(f, &app->scene);
    if (!rtface_set_source_file(f, path, app->scene.fps, err, sizeof err)) {
        app_set_status(app, "%s", err);
        return false;
    }
    if (f->dst >= 0) f->on = true;
    app_set_status(app, TR("Rosto: %s (%d quadros com rosto)"), f->src_label, f->ns);
    repose(app);
    return true;
}

bool ui_retarget_face_set_source_anim(App* app, FaceAnim* anim, const char* label) {
    RtFace* f = ui_retarget_face(app);
    if (f->snap) rtface_restore(f, &app->scene);
    g_fc.auto_src[0] = 0;
    // a project's path is shown by its last two folders ("Todos_..._project/exmr")
    char shown[256];
    const char* l = label ? label : "";
    int seps = 0;
    const char* cut = l;
    for (const char* p = l + strlen(l); p > l; p--)
        if ((p[-1] == '/' || p[-1] == '\\') && ++seps == 2) {
            cut = p;
            break;
        }
    snprintf(shown, sizeof shown, "%s", cut);
    if (!rtface_set_source_anim(f, anim, anim->fps > 0.0f ? anim->fps : app->scene.fps, RTF_SRC_MOCAP, shown)) return false;
    if (f->dst >= 0) f->on = true;
    repose(app);
    return true;
}

bool ui_retarget_face_set_source_mesh(App* app, int object) {
    RtFace* f = ui_retarget_face(app);
    if (f->snap) rtface_restore(f, &app->scene);
    if (!rtface_set_source_mesh(f, &app->scene, object)) return false;
    g_fc.auto_src[0] = 0;
    if (f->dst >= 0) f->on = true;
    repose(app);
    return true;
}

// The body's source changed: an RGB MoCap FBX with its face beside it gives the face's source
void ui_retarget_face_source_changed(App* app, int object) {
    Scene* s = &app->scene;
    RtFace* f = ui_retarget_face(app);
    int p = object >= 0 && object < s->object_count ? rig_prop_find(s, object, "", "rgbmocap_face") : -1;
    if (p < 0) return;
    uint32_t len = 0;
    const char* path = (const char*)rig_prop_data(s, &s->rig.props[p], &len);
    if (!path || !len || !path[0]) return;
    if (rtface_has_source(f) && (!g_fc.auto_src[0] || strcmp(g_fc.auto_src, path) == 0)) return; // the user's own source stays
    if (ui_retarget_face_set_source_file(app, path)) snprintf(g_fc.auto_src, sizeof g_fc.auto_src, "%s", path);
}

int ui_retarget_face_auto_map(App* app) {
    RtFace* f = ui_retarget_face(app);
    int n = rtface_auto_map(f, &app->scene);
    repose(app);
    face_status(app);
    return n;
}

// The map before the last "Limpar tudo" (the face's map is not in Ctrl+Z: this brings it back)
static struct {
    bool valid;
    int dst, count;
    MrtMapEntry map[MRT_MAP_MAX];
} g_face_cleared;

int ui_retarget_face_clear(App* app) {
    RtFace* f = ui_retarget_face(app);
    if (!f->prof || f->prof->map_count <= 0) return 0;
    g_face_cleared.valid = true;
    g_face_cleared.dst = f->dst;
    g_face_cleared.count = f->prof->map_count;
    memcpy(g_face_cleared.map, f->prof->map, sizeof f->prof->map[0] * (size_t)f->prof->map_count);
    int n = rtface_clear_all(f);
    g_fc.entry = -1;
    rtface_restore(f, &app->scene); // the face back to its rest
    repose(app);
    app_set_status(app, TR("Rosto: %d ligações removidas"), n);
    return n;
}

bool ui_retarget_face_unclear(App* app) {
    RtFace* f = ui_retarget_face(app);
    if (!g_face_cleared.valid || !f->prof || f->dst != g_face_cleared.dst) return false;
    f->prof->map_count = g_face_cleared.count;
    memcpy(f->prof->map, g_face_cleared.map, sizeof f->prof->map[0] * (size_t)g_face_cleared.count);
    g_face_cleared.valid = false;
    rtface_dirty(f);
    repose(app);
    face_status(app);
    return true;
}

int ui_retarget_face_add_key(App* app, const char* key) {
    RtFace* f = ui_retarget_face(app);
    int e = g_fc.expr >= 0 ? rtface_add_key(f, &app->scene, g_fc.expr, key) : -1;
    if (e >= 0) {
        g_fc.entry = e;
        if (!f->on && rtface_has_source(f)) f->on = true;
        app_set_status(app, "%s > %s", rtface_expr_name(f, g_fc.expr), f->prof->map[e].target);
        repose(app);
    }
    return e;
}

// A bone picked for an expression: a turn for the jaw, the eyes and the tongue, a move for the rest (the controls)
int ui_retarget_face_add_bone(App* app, const char* bone, int kind, int axis, float amount) {
    RtFace* f = ui_retarget_face(app);
    if (g_fc.expr < 0) return -1;
    if (kind < 0) {
        int g = rtface_expr_group(g_fc.expr);
        bool turn = g == RTF_G_JAW || g == RTF_G_TONGUE || (g == RTF_G_EYES && strstr(rtface_expr_name(f, g_fc.expr), "Look"));
        kind = turn ? MRT_FT_BONE_ROT : MRT_FT_BONE_LOC;
        axis = turn ? 0 : 2;
        float hl = f->fi.head_len > 0.01f ? f->fi.head_len : 0.2f;
        amount = turn ? 20.0f : 0.05f * hl;
    }
    int e = rtface_add_bone(f, &app->scene, g_fc.expr, bone, kind, axis, amount);
    if (e >= 0) {
        g_fc.entry = e;
        if (!f->on && rtface_has_source(f)) f->on = true;
        app_set_status(app, "%s > %s", rtface_expr_name(f, g_fc.expr), bone);
        repose(app);
    }
    return e;
}

int ui_retarget_face_mirror(App* app, int from_side) {
    RtFace* f = ui_retarget_face(app);
    int n = from_side ? rtface_mirror_side(f, &app->scene, from_side) : (g_fc.expr >= 0 ? rtface_mirror(f, &app->scene, g_fc.expr) : -1);
    repose(app);
    app_set_status(app, TR("Rosto: %d ligações espelhadas para o outro lado"), n > 0 ? n : 0);
    return n;
}

int ui_retarget_face_new_expr(App* app, const char* group, const char* name) {
    RtFace* f = ui_retarget_face(app);
    int e = rtface_expr_add(f, group, name);
    if (e >= 0) {
        ui_retarget_face_select(e);
        app_set_status(app, TR("Expressão própria criada: %s"), name);
    } else app_set_status(app, "%s", TR("Esse nome já existe ou não serve (sem '/'), ou o personagem já tem expressões demais."));
    return e;
}

int ui_retarget_face_add_route(App* app, int arkit, float weight) {
    RtFace* f = ui_retarget_face(app);
    int r = g_fc.expr >= 0 ? rtface_route_add(f, g_fc.expr, arkit, weight) : -1;
    if (r >= 0) {
        g_fc.route = r;
        if (!f->on && rtface_has_source(f) && f->dst >= 0) f->on = true;
        app_set_status(app, TR("%s da origem > %s"), face_arkit_name(arkit), rtface_expr_name(f, g_fc.expr));
        repose(app);
    }
    return r;
}

int ui_retarget_face_apply_preset(App* app, int preset) {
    RtFace* f = ui_retarget_face(app);
    int n = rtface_apply_preset(f, &app->scene, preset);
    g_fc.entry = g_fc.route = -1;
    repose(app);
    face_status(app);
    return n;
}

// --- Drawing --------------------------------------------------------------------------------------------------------------

static ImVec4_c col4(uint32_t c) { return (ImVec4_c){ (float)(c & 255) / 255.0f, (float)(c >> 8 & 255) / 255.0f, (float)(c >> 16 & 255) / 255.0f, 1.0f }; }

static bool name_hit(const char* name, const char* filter) {
    if (!filter[0]) return true;
    size_t fl = strlen(filter);
    for (const char* p = name; *p; p++) {
        size_t k = 0;
        while (k < fl && p[k] && ((p[k] | 32) == (filter[k] | 32))) k++;
        if (k == fl) return true;
    }
    return false;
}

static void source_part(App* app, float w, bool touch) {
    Scene* s = &app->scene;
    RtFace* f = ui_retarget_face(app);
    float h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    igSeparatorText(TR("Origem do rosto"));
    if (rtface_has_source(f)) {
        igTextWrapped("%s: %s", TR(rtface_source_name(f->src_kind)), f->src_label);
        int a = 0, b = 0;
        if (rtface_source_range(f, s, &a, &b)) igTextDisabled(TR("Quadros %d a %d"), a, b);
    } else igTextDisabled("%s", TR("Nenhuma: abra o rosto do mocap (.txt ou .csv), ou escolha uma malha com shape keys ARKit."));
    if (igButton(TR("Abrir rosto (.txt / .csv)..."), V2(w, h))) {
        char path[TL_PATH_MAX] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Rosto do mocap (ARKit .txt ou Live Link .csv)"), "txt;csv", path, sizeof path))
            if (ui_retarget_face_set_source_file(app, path)) g_fc.auto_src[0] = 0; // the user's: an import does not replace it
    }
    igSetItemTooltip("%s", TR("O rosto que o RGB MoCap grava ao lado do FBX (<nome>_face.txt) ou o CSV do Live Link Face: as 52 expressões ARKit por quadro."));
    // a mesh with ARKit keys (the Mocap tab puts the face there, or another character's face)
    const char* shown = f->src_kind == RTF_SRC_MESH && f->src_mesh >= 0 && f->src_mesh < s->object_count ? s->objects[f->src_mesh].name : TR("Malha com shape keys ARKit...");
    igSetNextItemWidth(w);
    if (igBeginCombo("##rffsrcmesh", shown, 0)) {
        bool any = false;
        for (int o = 0; o < s->object_count; o++) {
            int n = rtface_mesh_arkit_keys(s, o);
            if (n <= 0 || o == f->dst) continue;
            bool own = false; // the target's own meshes are where the face goes, not where it comes from
            for (int i = 0; i < f->fi.mesh_count && !own; i++) own = f->fi.meshes[i] == o;
            if (own) continue;
            any = true;
            char row[160];
            snprintf(row, sizeof row, TR("%s  (%d ARKit)"), s->objects[o].name, n);
            igPushID_Int(o);
            if (igSelectable_Bool(row, f->src_kind == RTF_SRC_MESH && f->src_mesh == o, 0, V2(0, 0))) ui_retarget_face_set_source_mesh(app, o);
            igPopID();
        }
        if (!any) igTextDisabled("%s", TR("Nenhuma outra malha com shape keys ARKit na cena."));
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Uma malha com shape keys de nomes ARKit animadas (por exemplo onde a aba Mocap pôs o rosto): os valores dela a cada quadro."));
}

static void target_part(App* app, float w) {
    Scene* s = &app->scene;
    RtFace* f = ui_retarget_face(app);
    RetargetJob* j = ui_retarget_job(app);
    igSeparatorText(TR("Rosto do destino"));
    // a face alone: a mesh with shape keys when the job has no armature
    if (j->dst < 0) {
        const char* shown = f->dst >= 0 && f->dst < s->object_count ? s->objects[f->dst].name : TR("(escolha o personagem)");
        igSetNextItemWidth(w);
        if (igBeginCombo("##rffdst", shown, 0)) {
            for (int o = 0; o < s->object_count; o++) {
                const Object* ob = &s->objects[o];
                bool keys = ob->type == OBJ_MESH && ob->mesh >= 0 && s->meshes[ob->mesh].sk && s->meshes[ob->mesh].sk->count > 1;
                if (!keys || o == f->src_mesh) continue;
                igPushID_Int(o);
                if (igSelectable_Bool(ob->name, o == f->dst, 0, V2(0, 0))) ui_retarget_face_set_target(app, o);
                igPopID();
            }
            igEndCombo();
        }
        igSetItemTooltip("%s", TR("Sem armature de destino, o rosto vai para as shape keys de uma malha."));
    }
    if (f->dst < 0) {
        igTextDisabled("%s", TR("Escolha o personagem de destino."));
        return;
    }
    char sum[256];
    mrt_face_summary(&f->fi, sum, sizeof sum);
    igPushTextWrapPos(0.0f);
    igTextDisabled("%s", sum);
    igPopTextWrapPos();
    int c[RTF_EXPR_STATE_COUNT];
    rtface_counts(f, s, c);
    igTextColored(col4(rtface_expr_color(RTF_EXPR_OK)), "%d", c[RTF_EXPR_OK]);
    igSetItemTooltip("%s", TR("Expressões ligadas"));
    igSameLine(0, 4.0f * ui_s());
    igTextColored(col4(rtface_expr_color(RTF_EXPR_SUGGESTED)), "%d", c[RTF_EXPR_SUGGESTED]);
    igSetItemTooltip("%s", TR("Expressões sugeridas (confira)"));
    igSameLine(0, 4.0f * ui_s());
    igTextColored(col4(rtface_expr_color(RTF_EXPR_NONE)), "%d", c[RTF_EXPR_NONE]);
    igSetItemTooltip("%s", TR("Expressões sem alvo"));
}

// One row of the list: a dot of its state, its name (an own one marked with *), how many links
static void expr_row(App* app, RtFace* f, ImDrawList* dl, int e, float rh, bool touch) {
    Scene* s = &app->scene;
    float sc = ui_s();
    int st = rtface_expr_state(f, s, e);
    int n = rtface_entries(f, e, NULL, 0);
    bool own = rtface_expr_is_own(e), routed = rtface_expr_routed(f, e);
    char row[128];
    snprintf(row, sizeof row, "      %s%s%s", rtface_expr_name(f, e), own ? " *" : "", routed ? " <" : "");
    if (n > 0) {
        size_t l = strlen(row);
        snprintf(row + l, sizeof row - l, "  (%d)", n);
    }
    igPushID_Int(e);
    ImVec2_c at = igGetCursorScreenPos();
    if (st == RTF_EXPR_NONE) igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
    if (igSelectable_Bool(row, e == g_fc.expr, 0, V2(0, rh))) {
        if (g_fc.expr != e && g_fc.test > 0.0f) ui_retarget_face_test(app, 0.0f);
        ui_retarget_face_select(e);
    }
    if (st == RTF_EXPR_NONE) igPopStyleColor(1);
    if (own) igSetItemTooltip("%s: %s (%s)", rtface_expr_name(f, e), TR(rtface_expr_state_name(st)), TR("expressão própria do personagem"));
    else igSetItemTooltip("%s: %s", rtface_expr_name(f, e), TR(rtface_expr_state_name(st)));
    float lh = rh > 0 ? rh : igGetTextLineHeight();
    ImDrawList_AddCircleFilled(dl, V2(at.x + 8.0f * sc, at.y + lh * 0.5f), 4.5f * sc * (touch ? 1.3f : 1.0f), rtface_expr_color(st), 12);
    igPopID();
}

// The groups of the own expressions that are not a built-in group's, each once ("" first: shown as "Próprias")
static int own_groups(const RtFace* f, char (*out)[48], int cap) {
    int n = 0, count = rtface_expr_count(f);
    for (int e = MRT_EXPR_ARKIT; e < count; e++) {
        char g[48];
        if (rtface_expr_list_group(f, e, g, sizeof g) >= 0) continue;
        bool dup = false;
        for (int q = 0; q < n && !dup; q++) dup = strcmp(out[q], g) == 0;
        if (!dup && n < cap) snprintf(out[n++], 48, "%s", g);
    }
    return n;
}

// "New expression": its name and group
static void new_expr_popup(App* app) {
    RtFace* f = ui_retarget_face(app);
    if (!igBeginPopup("##rffnew", 0)) return;
    float sc = ui_s(), w = 240.0f * sc;
    igTextUnformatted(TR("Nova expressão própria"), NULL);
    igSetNextItemWidth(w);
    if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
    igInputTextWithHint("##rffnn", TR("Nome (ex.: OrelhaLevanta)"), g_fc.new_name, sizeof g_fc.new_name, 0, NULL, NULL);
    igSetNextItemWidth(w);
    igInputTextWithHint("##rffng", TR("Grupo (ex.: Orelhas)"), g_fc.new_group, sizeof g_fc.new_group, 0, NULL, NULL);
    igSameLine(0, -1);
    if (igBeginCombo("##rffngc", "", ImGuiComboFlags_NoPreview)) {
        for (int g = 0; g < RTF_G_COUNT; g++)
            if (igSelectable_Bool(TR(rtface_group_name(g)), false, 0, V2(0, 0))) snprintf(g_fc.new_group, sizeof g_fc.new_group, "%s", TR(rtface_group_name(g)));
        char groups[16][48];
        int ng = own_groups(f, groups, 16);
        for (int g = 0; g < ng; g++)
            if (groups[g][0] && igSelectable_Bool(groups[g], false, 0, V2(0, 0))) snprintf(g_fc.new_group, sizeof g_fc.new_group, "%s", groups[g]);
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Os grupos que já existem"));
    bool ok = g_fc.new_name[0] && !strchr(g_fc.new_name, '/') && !strchr(g_fc.new_group, '/') && rtface_expr_find(f, g_fc.new_name) < 0;
    if (g_fc.new_name[0] && !ok) igTextColored(col4(rtjob_role_color(RTJ_ROLE_MISSING)), "%s", TR("Esse nome já existe (ou tem '/')."));
    igBeginDisabled(!ok);
    if (igButton(TR("Criar"), V2(0, 0))) {
        ui_retarget_face_new_expr(app, g_fc.new_group, g_fc.new_name);
        g_fc.new_name[0] = 0;
        igCloseCurrentPopup();
    }
    igEndDisabled();
    igSameLine(0, -1);
    if (igButton(TR("Cancelar"), V2(0, 0))) igCloseCurrentPopup();
    igEndPopup();
}

// The expressions by group: the 52 named as ARKit's and the character's own ones (in their groups, or groups of their
// own after the built-in ones)
static void expr_list(App* app, float list_h, bool touch) {
    RtFace* f = ui_retarget_face(app);
    igBeginDisabled(f->dst < 0);
    if (igButton(TR("+ Nova expressão..."), V2(-1, touch ? igGetFrameHeight() * 1.2f : 0))) {
        g_fc.new_name[0] = 0;
        igOpenPopup_Str("##rffnew", 0);
    }
    igEndDisabled();
    igSetItemTooltip("%s", TR("Uma expressão que o ARKit não tem (uma orelha, um focinho, um rosto não humano): ligue-a a shape keys ou ossos e diga de que expressões da origem ela vem."));
    new_expr_popup(app);
    list_h -= igGetFrameHeightWithSpacing();
    if (!igBeginChild_Str("##rffexprs", V2(0, fmaxf(list_h, 60.0f * ui_s())), ImGuiChildFlags_Borders, 0)) {
        igEndChild();
        return;
    }
    ImDrawList* dl = igGetWindowDrawList();
    float rh = touch ? igGetFrameHeight() : 0.0f;
    int count = rtface_expr_count(f);
    for (int g = 0; g < RTF_G_COUNT; g++) {
        igSeparatorText(TR(rtface_group_name(g)));
        for (int e = 0; e < count; e++)
            if (rtface_expr_list_group(f, e, NULL, 0) == g) expr_row(app, f, dl, e, rh, touch);
    }
    char groups[16][48];
    int ng = own_groups(f, groups, 16);
    for (int g = 0; g < ng; g++) {
        igSeparatorText(groups[g][0] ? groups[g] : TR("Próprias"));
        for (int e = MRT_EXPR_ARKIT; e < count; e++) {
            char gg[48];
            if (rtface_expr_list_group(f, e, gg, sizeof gg) < 0 && strcmp(gg, groups[g]) == 0) expr_row(app, f, dl, e, rh, touch);
        }
    }
    igEndChild();
}

static const char* const CURVE_NAME[] = { N_("Linear"), N_("Suave"), N_("Começa devagar"), N_("Termina devagar") };
static void curve_preset(float c[5], int k) {
    for (int i = 0; i < 5; i++) {
        float x = (float)i * 0.25f;
        c[i] = k == 1 ? x * x * (3.0f - 2.0f * x) : k == 2 ? x * x : k == 3 ? 1.0f - (1.0f - x) * (1.0f - x) : x;
    }
}
static int curve_kind(const float c[5]) {
    for (int k = 0; k < 4; k++) {
        float t[5];
        curve_preset(t, k);
        bool same = true;
        for (int i = 0; i < 5 && same; i++) same = fabsf(t[i] - c[i]) < 1e-3f;
        if (same) return k;
    }
    return -1;
}

// One link of the selected expression: what it moves and how
static bool entry_editor(App* app, MrtMapEntry* e, bool touch) {
    (void)app;
    (void)touch;
    bool ch = false;
    ch |= ui_prop_check(TR("Ligada"), &e->on);
    if (e->kind == MRT_FT_KEY) {
        ch |= ui_prop_slider_float(TR("No 0 (de)"), &e->from, -1.0f, 1.0f, "%.2f");
        igSetItemTooltip("%s", TR("O valor da shape key quando a expressão está em 0."));
        ch |= ui_prop_slider_float(TR("No 1 (até)"), &e->amount, -1.0f, 2.0f, "%.2f");
        igSetItemTooltip("%s", TR("O valor da shape key quando a expressão está no máximo (1)."));
    } else {
        static const char* chan[2];
        chan[0] = TR("Rotação"), chan[1] = TR("Posição");
        int c = e->kind == MRT_FT_BONE_LOC ? 1 : 0;
        if (ui_prop_combo(TR("Canal"), &c, chan, 2)) {
            int nk = c ? MRT_FT_BONE_LOC : MRT_FT_BONE_ROT;
            if (nk != e->kind) {
                // a turn of 20° becomes a move of 1 cm and back: the same scale of motion
                e->amount = nk == MRT_FT_BONE_LOC ? e->amount * 0.0005f : e->amount * 2000.0f;
                e->from = nk == MRT_FT_BONE_LOC ? e->from * 0.0005f : e->from * 2000.0f;
                e->kind = nk;
            }
            ch = true;
        }
        static const char* const axes[3] = { "X", "Y", "Z" };
        ch |= ui_prop_combo(TR("Eixo"), &e->axis, axes, 3);
        ch |= ui_prop_check(TR("Eixos do próprio osso"), &e->local);
        igSetItemTooltip("%s", TR("Ligado: o eixo é o do osso (como o Modo Pose gira). Desligado: o eixo da armature (X a esquerda do personagem, -Y a frente, Z para cima)."));
        if (e->kind == MRT_FT_BONE_ROT) {
            ch |= ui_prop_float(TR("No 0 (de)"), &e->from, 0.5f, -180.0f, 180.0f, "%.1f°");
            ch |= ui_prop_float(TR("No 1 (até)"), &e->amount, 0.5f, -180.0f, 180.0f, "%.1f°");
        } else {
            ch |= ui_prop_float(TR("No 0 (de)"), &e->from, 0.0005f, -10.0f, 10.0f, "%.4f m");
            ch |= ui_prop_float(TR("No 1 (até)"), &e->amount, 0.0005f, -10.0f, 10.0f, "%.4f m");
        }
    }
    static const char* curves[4];
    for (int i = 0; i < 4; i++) curves[i] = TR(CURVE_NAME[i]);
    int k = curve_kind(e->curve);
    int shown = k < 0 ? 0 : k;
    if (ui_prop_combo(TR("Curva"), &shown, curves, 4)) {
        curve_preset(e->curve, shown);
        ch = true;
    }
    if (k < 0) {
        ui_prop_label("");
        igTextDisabled("%s", TR("(curva própria)"));
    }
    if (igTreeNode_Str(TR("Pontos da curva"))) {
        static const char* const pts[5] = { "0", "0.25", "0.5", "0.75", "1" };
        for (int i = 0; i < 5; i++) ch |= ui_prop_slider_float(pts[i], &e->curve[i], 0.0f, 1.5f, "%.2f");
        igTreePop();
    }
    if (ch) e->sure = true;
    return ch;
}

// An own expression: its name, its group, removing it
static void own_part(App* app, float w, float bw, float h) {
    RtFace* f = ui_retarget_face(app);
    (void)w;
    if (g_fc.rename_of != g_fc.expr) {
        snprintf(g_fc.rename, sizeof g_fc.rename, "%s", rtface_expr_name(f, g_fc.expr));
        g_fc.rename_of = g_fc.expr;
    }
    igSetNextItemWidth(bw);
    if (igInputText("##rffren", g_fc.rename, sizeof g_fc.rename, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) ||
        igIsItemDeactivatedAfterEdit()) {
        if (!rtface_expr_rename(f, g_fc.expr, g_fc.rename)) {
            app_set_status(app, "%s", TR("Esse nome já existe ou não serve (sem '/')."));
            snprintf(g_fc.rename, sizeof g_fc.rename, "%s", rtface_expr_name(f, g_fc.expr));
        }
    }
    igSetItemTooltip("%s", TR("O nome da expressão (Enter para trocar)"));
    igSameLine(0, -1);
    char gname[48];
    int lg = rtface_expr_list_group(f, g_fc.expr, gname, sizeof gname);
    igSetNextItemWidth(bw);
    if (igBeginCombo("##rffgrp", lg >= 0 ? TR(rtface_group_name(lg)) : gname[0] ? gname : TR("Próprias"), 0)) {
        for (int g = 0; g < RTF_G_COUNT; g++)
            if (igSelectable_Bool(TR(rtface_group_name(g)), lg == g, 0, V2(0, 0))) rtface_expr_set_group(f, g_fc.expr, TR(rtface_group_name(g)));
        if (igSelectable_Bool(TR("Próprias"), lg < 0 && !gname[0], 0, V2(0, 0))) rtface_expr_set_group(f, g_fc.expr, "");
        char groups[16][48];
        int ng = own_groups(f, groups, 16);
        for (int g = 0; g < ng; g++)
            if (groups[g][0] && igSelectable_Bool(groups[g], lg < 0 && strcmp(gname, groups[g]) == 0, 0, V2(0, 0))) rtface_expr_set_group(f, g_fc.expr, groups[g]);
        igSeparator();
        static char ng_text[48];
        igSetNextItemWidth(160.0f * ui_s());
        if (igInputTextWithHint("##rffgnew", TR("Grupo novo"), ng_text, sizeof ng_text, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && ng_text[0]) {
            rtface_expr_set_group(f, g_fc.expr, ng_text);
            ng_text[0] = 0;
            igCloseCurrentPopup();
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("O grupo em que a expressão aparece na lista"));
    if (ui_button(TR("Apagar expressão"), ICON_TRASH, -1.0f)) {
        char nm[64];
        snprintf(nm, sizeof nm, "%s", rtface_expr_name(f, g_fc.expr));
        rtface_restore(f, &app->scene);
        rtface_expr_remove(f, g_fc.expr);
        ui_retarget_face_select(-1);
        repose(app);
        app_set_status(app, TR("Expressão própria apagada: %s"), nm);
    }
    igSetItemTooltip("%s", TR("Apaga esta expressão própria com as ligações e o que a alimenta."));
    (void)h;
}

// What feeds the selected expression from the source (the routes): many to many, each with a weight and a curve
static void routes_part(App* app, bool touch) {
    RtFace* f = ui_retarget_face(app);
    float h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    igSeparatorText(TR("Vem da origem"));
    int ri[48];
    int nr = rtface_routes(f, g_fc.expr, ri, 48);
    if (nr > 48) nr = 48;
    bool own = rtface_expr_is_own(g_fc.expr);
    igPushTextWrapPos(0.0f);
    if (nr == 0 && !own) igTextDisabled(TR("%s da origem, peso 1 (o padrão). Acrescente outras para misturar."), rtface_expr_name(f, g_fc.expr));
    else if (nr == 0) igTextDisabled("%s", TR("Nada ainda: escolha abaixo as expressões da origem que a movem (senão ela fica parada)."));
    igPopTextWrapPos();
    for (int k = 0; k < nr; k++) {
        MrtMapEntry* r = &f->prof->map[ri[k]];
        char row[128];
        snprintf(row, sizeof row, "%s  x %.2f%s", r->target, (double)r->amount, r->from != 0.0f ? " (+)" : "");
        igPushID_Int(ri[k] + 10000);
        float xw = igGetFrameHeight();
        igPushStyleColor_U32(ImGuiCol_Text, r->on ? rtface_expr_color(RTF_EXPR_OK) : g_theme.text_dim);
        if (igSelectable_Bool(row, g_fc.route == ri[k], 0, V2(igGetContentRegionAvail().x - xw - igGetStyle()->ItemSpacing.x, touch ? igGetFrameHeight() : 0)))
            g_fc.route = g_fc.route == ri[k] ? -1 : ri[k];
        igPopStyleColor(1);
        igSetItemTooltip("%s", TR("Esta expressão da origem, vezes o peso, entra nesta expressão do personagem (soma com as outras, de 0 a 1)."));
        igSameLine(0, -1);
        bool del = igButton("x", V2(xw, 0));
        igSetItemTooltip("%s", TR("Tirar esta origem"));
        igPopID();
        if (del) {
            if (g_fc.route == ri[k]) g_fc.route = -1;
            rtface_remove_entry(f, ri[k]);
            repose(app);
            return; // the indices moved
        }
    }
    if (g_fc.route >= 0 && g_fc.route < f->prof->map_count && f->prof->map[g_fc.route].kind == MRT_FT_ROUTE && f->prof->map[g_fc.route].src == g_fc.expr) {
        MrtMapEntry* r = &f->prof->map[g_fc.route];
        bool ch = false;
        igIndent(8.0f * ui_s());
        ch |= ui_prop_check(TR("Ligada"), &r->on);
        ch |= ui_prop_slider_float(TR("Peso (no 1)"), &r->amount, -2.0f, 2.0f, "%.2f");
        igSetItemTooltip("%s", TR("Quanto esta expressão do personagem recebe quando a da origem está no máximo (1). Negativo tira."));
        ch |= ui_prop_slider_float(TR("No 0 (de)"), &r->from, -1.0f, 1.0f, "%.2f");
        igSetItemTooltip("%s", TR("O que ela recebe quando a da origem está em 0."));
        static const char* curves[4];
        for (int i = 0; i < 4; i++) curves[i] = TR(CURVE_NAME[i]);
        int kc = curve_kind(r->curve), shown = kc < 0 ? 0 : kc;
        if (ui_prop_combo(TR("Curva"), &shown, curves, 4)) curve_preset(r->curve, shown), ch = true;
        igUnindent(8.0f * ui_s());
        if (ch) repose(app);
    }
    // add a source value
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##rffaddroute", TR("Acrescentar da origem..."), ImGuiComboFlags_HeightLarge)) {
        for (int g = 0; g < RTF_G_COUNT; g++) {
            igSeparatorText(TR(rtface_group_name(g)));
            for (int a = 0; a < FACE_ARKIT_COUNT; a++) {
                if (rtface_expr_group(a) != g) continue;
                bool there = false;
                for (int k = 0; k < nr && !there; k++) there = strcmp(f->prof->map[ri[k]].target, face_arkit_name(a)) == 0;
                igPushID_Int(a);
                if (igSelectable_Bool(face_arkit_name(a), there, 0, V2(0, 0))) ui_retarget_face_add_route(app, a, 1.0f);
                igPopID();
            }
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Uma expressão da origem (ARKit: o arquivo, o Live Link ou o rastreio da aba Mocap) que move esta. Uma da origem pode mover várias do personagem."));
    if (nr > 0 && !own) {
        if (igButton(TR("Voltar ao padrão"), V2(-1, h))) {
            rtface_routes_reset(f, g_fc.expr);
            g_fc.route = -1;
            repose(app);
        }
        igSetItemTooltip("%s", TR("Tira as origens: a expressão volta a vir só da de mesmo nome."));
    }
    // where the source's value of this name goes besides
    if (!own) {
        int fi[16];
        int nf = rtface_routes_from(f, g_fc.expr, fi, 16);
        if (nf > 16) nf = 16;
        char also[256] = "";
        for (int k = 0; k < nf; k++) {
            int to = f->prof->map[fi[k]].src;
            if (to == g_fc.expr) continue;
            size_t l = strlen(also);
            snprintf(also + l, sizeof also - l, "%s%s", l ? ", " : "", rtface_expr_name(f, to));
        }
        if (also[0]) {
            igPushTextWrapPos(0.0f);
            igTextDisabled(TR("%s da origem também move: %s"), rtface_expr_name(f, g_fc.expr), also);
            igPopTextWrapPos();
        }
    }
}

// The selected expression: test, its links, adding a shape key or a bone
static void expr_part(App* app, bool touch) {
    Scene* s = &app->scene;
    RtFace* f = ui_retarget_face(app);
    float w = igGetContentRegionAvail().x, bw = (w - igGetStyle()->ItemSpacing.x) * 0.5f, h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    igSeparatorText(TR("Expressão selecionada"));
    if (g_fc.expr < 0) {
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Clique numa expressão da lista e depois na shape key ou no osso que ela mexe."));
        igPopTextWrapPos();
        return;
    }
    int st = rtface_expr_state(f, s, g_fc.expr);
    bool own = rtface_expr_is_own(g_fc.expr);
    igTextColored(col4(rtface_expr_color(st)), "%s", rtface_expr_name(f, g_fc.expr));
    igSameLine(0, 8.0f * ui_s());
    char gname[48];
    int lg = rtface_expr_list_group(f, g_fc.expr, gname, sizeof gname);
    igTextDisabled("(%s, %s)", lg >= 0 ? TR(rtface_group_name(lg)) : gname[0] ? gname : TR("Próprias"), TR(rtface_expr_state_name(st)));
    if (own) own_part(app, w, bw, h);
    if (g_fc.expr < 0) return; // removed
    // test
    float t = g_fc.test;
    igSetNextItemWidth(w - igCalcTextSize(TR("Testar"), NULL, false, -1).x - igGetStyle()->ItemSpacing.x - igGetStyle()->FramePadding.x * 2.0f);
    igBeginDisabled(f->dst < 0);
    if (igSliderFloat("##rfftest", &t, 0.0f, 1.0f, TR("Testar %.2f"), 0)) ui_retarget_face_test(app, t);
    igSetItemTooltip("%s", TR("Mexe só esta expressão no personagem, para conferir as ligações. Volte a 0 para parar."));
    igSameLine(0, -1);
    if (igButton(TR("Testar"), V2(0, 0))) ui_retarget_face_test(app, g_fc.test > 0.0f ? 0.0f : 1.0f);
    igEndDisabled();
    // the links
    int idx[64];
    int n = rtface_entries(f, g_fc.expr, idx, 64);
    if (n > 64) n = 64;
    if (n == 0) igTextDisabled("%s", TR("Sem alvo: escolha abaixo uma shape key ou um osso."));
    for (int k = 0; k < n; k++) {
        MrtMapEntry* e = &f->prof->map[idx[k]];
        bool found = e->kind == MRT_FT_KEY ? rtface_target_has_key(f, s, e->target) : rtface_target_has_bone(f, s, e->target);
        char row[160];
        static const char* const ax = "XYZ";
        if (e->kind == MRT_FT_KEY) snprintf(row, sizeof row, "%s  %s  %.2f > %.2f", TR("Shape key"), e->target, (double)e->from, (double)e->amount);
        else if (e->kind == MRT_FT_BONE_ROT)
            snprintf(row, sizeof row, "%s  %s  %s %c  %.0f° > %.0f°", TR("Osso"), e->target, TR("rot."), ax[e->axis], (double)e->from, (double)e->amount);
        else snprintf(row, sizeof row, "%s  %s  %s %c  %.3f > %.3f m", TR("Osso"), e->target, TR("pos."), ax[e->axis], (double)e->from, (double)e->amount);
        igPushID_Int(idx[k]);
        uint32_t c = !found ? rtjob_role_color(RTJ_ROLE_MISSING) : e->sure ? rtface_expr_color(RTF_EXPR_OK) : rtface_expr_color(RTF_EXPR_SUGGESTED);
        igPushStyleColor_U32(ImGuiCol_Text, e->on ? c : g_theme.text_dim);
        float xw = igGetFrameHeight();
        if (igSelectable_Bool(row, g_fc.entry == idx[k], 0, V2(igGetContentRegionAvail().x - xw - igGetStyle()->ItemSpacing.x, touch ? igGetFrameHeight() : 0)))
            g_fc.entry = g_fc.entry == idx[k] ? -1 : idx[k];
        igPopStyleColor(1);
        if (!found) igSetItemTooltip("%s", TR("O personagem não tem este alvo."));
        else if (!e->sure) igSetItemTooltip("%s", TR("Sugerida pelo mapa automático: confira com Testar e edite, ou clique em Confirmar."));
        igSameLine(0, -1);
        bool del = igButton("x", V2(xw, 0));
        igSetItemTooltip("%s", TR("Tirar esta ligação"));
        igPopID();
        if (del) {
            if (g_fc.entry == idx[k]) g_fc.entry = -1;
            rtface_remove_entry(f, idx[k]);
            repose(app);
            return; // the indices moved
        }
    }
    if (g_fc.entry >= 0 && g_fc.entry < f->prof->map_count && f->prof->map[g_fc.entry].src == g_fc.expr) {
        igIndent(8.0f * ui_s());
        if (entry_editor(app, &f->prof->map[g_fc.entry], touch)) repose(app);
        igUnindent(8.0f * ui_s());
    }
    bool sug = st == RTF_EXPR_SUGGESTED;
    igBeginDisabled(!sug);
    if (igButton(TR("Confirmar"), V2(bw, h))) {
        rtface_confirm_expr(f, g_fc.expr);
        face_status(app);
    }
    igEndDisabled();
    igSetItemTooltip("%s", TR("As sugestões desta expressão passam a ligadas (verde)."));
    igSameLine(0, -1);
    igBeginDisabled(n == 0);
    if (igButton(TR("Limpar expressão"), V2(bw, h))) {
        rtface_clear_expr(f, g_fc.expr);
        g_fc.entry = -1;
        repose(app);
    }
    igEndDisabled();
    int mirror = rtface_mirror_expr_of(f, g_fc.expr);
    if (mirror >= 0) {
        char lbl[128];
        snprintf(lbl, sizeof lbl, TR("Copiar espelhado para %s"), rtface_expr_name(f, mirror));
        igBeginDisabled(n == 0);
        if (igButton(lbl, V2(-1, h))) ui_retarget_face_mirror(app, 0);
        igEndDisabled();
    }
    routes_part(app, touch);
    // add a target
    igSeparatorText(TR("Ligar a"));
    if (igRadioButton_Bool(TR("Shape key"), g_fc.add_kind == 0)) g_fc.add_kind = 0;
    igSameLine(0, -1);
    igBeginDisabled(f->fi.arm < 0);
    if (igRadioButton_Bool(TR("Osso / controle"), g_fc.add_kind == 1)) g_fc.add_kind = 1;
    igEndDisabled();
    if (f->fi.arm < 0) g_fc.add_kind = 0;
    else if (rtface_target_keys(f, s, NULL, 0) == 0) g_fc.add_kind = 1; // no shape keys: the bones and controls
    Armature* a = f->fi.arm >= 0 && f->fi.arm < s->object_count ? object_armature(s, &s->objects[f->fi.arm]) : NULL;
    if (g_fc.add_kind == 1 && a) {
        // a bone made active in the 3D view since the pick began is the pick
        if (g_fc.picking && a->active >= 0 && a->active != g_fc.seen_active) {
            g_fc.seen_active = a->active;
            ui_retarget_face_add_bone(app, a->bones[a->active].name, -1, 0, 0.0f);
        }
        if (igButton(g_fc.picking ? TR("Escolhendo na vista 3D...") : TR("Escolher na vista 3D"), V2(-1, h))) {
            g_fc.picking = !g_fc.picking;
            if (g_fc.picking) {
                if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
                scene_select_only(s, f->fi.arm);
                app_set_mode(app, MODE_POSE);
                g_fc.seen_active = a->active;
                app_set_status(app, TR("Clique no osso ou controle de %s na vista 3D"), rtface_expr_name(f, g_fc.expr));
            }
        }
        igSetItemTooltip("%s", TR("Põe a armature em Modo Pose: o osso em que você clicar na vista 3D é ligado à expressão selecionada."));
    } else g_fc.picking = false;
    igSetNextItemWidth(-1.0f);
    igInputTextWithHint("##rfffilter", g_fc.add_kind ? TR("Buscar osso") : TR("Buscar shape key"), g_fc.filter, sizeof g_fc.filter, 0, NULL, NULL);
    float list_h = touch ? 220.0f * ui_s() : fmaxf(110.0f * ui_s(), igGetContentRegionAvail().y - 4.0f);
    if (igBeginChild_Str("##rfftargets", V2(0, list_h), ImGuiChildFlags_Borders, 0)) {
        if (g_fc.add_kind == 0) {
            static const char* names[1024];
            int nk = rtface_target_keys(f, s, names, 1024);
            if (nk > 1024) nk = 1024;
            if (nk == 0) igTextDisabled("%s", TR("O personagem não tem shape keys."));
            for (int k = 0; k < nk; k++) {
                if (!name_hit(names[k], g_fc.filter)) continue;
                int sug = mrt_face_arkit_of_name(names[k]);
                igPushID_Int(k);
                bool mine = false;
                for (int q = 0; q < n && !mine; q++) mine = f->prof->map[idx[q]].kind == MRT_FT_KEY && strcmp(f->prof->map[idx[q]].target, names[k]) == 0;
                bool driven = rtface_key_driven(f, s, names[k]);
                char lbl[128];
                snprintf(lbl, sizeof lbl, driven ? "%s  (driver)" : "%s", names[k]);
                if (sug >= 0 && sug != g_fc.expr) igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
                if (igSelectable_Bool(lbl, mine, 0, V2(0, touch ? igGetFrameHeight() : 0))) ui_retarget_face_add_key(app, names[k]);
                if (sug >= 0 && sug != g_fc.expr) igPopStyleColor(1);
                if (driven) igSetItemTooltip("%s", TR("Um driver move esta shape key a partir de um osso (um slider do painel do rosto): a ligação vai para o osso, que é o que recebe as keys."));
                igPopID();
            }
        } else if (a) {
            // the face's bones first (under the head), then the others
            int hb = armature_find_bone(a, f->fi.head_bone);
            for (int pass = 0; pass < 2; pass++) {
                if (pass == 1) igSeparatorText(TR("Outros ossos"));
                for (int b = 0; b < a->bone_count; b++) {
                    bool face_bone = hb >= 0 && b != hb && armature_bone_is_ancestor(a, hb, b);
                    if ((pass == 0) != face_bone || !name_hit(a->bones[b].name, g_fc.filter)) continue;
                    bool mine = false;
                    for (int q = 0; q < n && !mine; q++) mine = f->prof->map[idx[q]].kind != MRT_FT_KEY && strcmp(f->prof->map[idx[q]].target, a->bones[b].name) == 0;
                    igPushID_Int(b);
                    if (igSelectable_Bool(a->bones[b].name, mine, 0, V2(0, touch ? igGetFrameHeight() : 0))) ui_retarget_face_add_bone(app, a->bones[b].name, -1, 0, 0.0f);
                    igPopID();
                }
            }
        }
    }
    igEndChild();
}

static void options_part(App* app, bool touch) {
    Scene* s = &app->scene;
    RtFace* f = ui_retarget_face(app);
    float w = igGetContentRegionAvail().x, bw = (w - igGetStyle()->ItemSpacing.x) * 0.5f, h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    igSeparatorText(TR("Rosto"));
    bool on = f->on;
    igBeginDisabled(!rtface_has_source(f) || f->dst < 0);
    if (ui_prop_check(TR("Levar o rosto"), &on)) {
        f->on = on;
        if (!on) rtface_restore(f, s);
        repose(app);
    }
    igEndDisabled();
    igSetItemTooltip("%s", TR("A prévia ao vivo e o Assar levam o rosto junto com o corpo."));
    igBeginDisabled(f->dst < 0);
    if (igButton(TR("Mapear automático"), V2(bw, h))) ui_retarget_face_auto_map(app);
    igSetItemTooltip("%s", TR("Refaz o mapa pelos nomes: shape keys ARKit, os apelidos do VRM e do CC, nomes em português (boca, olho, sobrancelha, sorriso, abre, fecha...), a mandíbula, os olhos, a língua e os controles do Auto-Rig Pro. Shape keys movidas por drivers de um painel vão pelos ossos-slider. Troca as ligações das 52; as expressões próprias ficam."));
    igSameLine(0, -1);
    bool undo_clear = g_face_cleared.valid && g_face_cleared.dst == f->dst && (!f->prof || f->prof->map_count == 0);
    if (undo_clear) {
        if (ui_button(TR("Desfazer limpeza"), ICON_UNDO, bw)) ui_retarget_face_unclear(app);
        igSetItemTooltip("%s", TR("Volta o mapa do rosto de antes do Limpar tudo."));
    } else {
        igBeginDisabled(!f->prof || f->prof->map_count == 0);
        if (ui_button(TR("Limpar tudo"), ICON_TRASH, bw)) ui_retarget_face_clear(app);
        igEndDisabled();
        igSetItemTooltip("%s", TR("Tira todas as ligações do rosto: nenhuma expressão move shape key ou osso."));
    }
    // a preset: the studio characters' Portuguese keys (and the panels' sliders that drive them)
    {
        int np = mrt_face_preset_count();
        static const char* pn[8];
        for (int i = 0; i < np && i < 8; i++) pn[i] = TR(mrt_face_preset_name(i));
        if (g_fc.preset < 0 || g_fc.preset >= np) g_fc.preset = 0;
        igSetNextItemWidth(bw);
        igCombo_Str_arr("##rffpreset", &g_fc.preset, pn, np < 8 ? np : 8, -1);
        igSetItemTooltip("%s", TR("Predefinição: ARKit > Sorrindo, Bochecha, BocaAbre, DenteAbre, BocaTriste, BocaSurpreso, OlhoFecha (.L/.R), OlhoFeliz, OlhoTriste, SobranCima, SobranBaixo, SobranLado. DenteMove e SobranGira não têm par no ARKit: ligue-os a uma expressão própria."));
        igSameLine(0, -1);
        if (igButton(TR("Aplicar predefinição"), V2(bw, h))) ui_retarget_face_apply_preset(app, g_fc.preset);
        igSetItemTooltip("%s", TR("Troca as ligações das 52 expressões pelas da predefinição (as expressões próprias e o que as alimenta ficam). Shape keys movidas por drivers vão pelos ossos do painel."));
    }
    if (igButton(TR("Espelhar E > D"), V2(bw, h))) ui_retarget_face_mirror(app, 1);
    igSetItemTooltip("%s", TR("Cada expressão do lado esquerdo (…Left) dá as suas ligações à do lado direito, com os nomes espelhados (.l > .r, _L > _R, Left > Right)."));
    igSameLine(0, -1);
    if (igButton(TR("Espelhar D > E"), V2(bw, h))) ui_retarget_face_mirror(app, 2);
    if (f->prof) {
        bool ch = false;
        ch |= ui_prop_slider_float(TR("Intensidade"), &f->prof->face_gain, 0.0f, 2.0f, "%.2f");
        igSetItemTooltip("%s", TR("Todas as expressões vezes este valor."));
        ch |= ui_prop_slider_float(TR("Suavizar"), &f->prof->face_smooth, 0.0f, 0.9f, "%.2f");
        igSetItemTooltip("%s", TR("Suaviza os valores do rosto no tempo (0: como vieram)."));
        if (ch) repose(app);
    }
    igEndDisabled();
}

// The Face part: the expressions on the left, the selected one in the middle, the options on the right (a phone: one
// column that scrolls)
void ui_retarget_face_draw(App* app, bool touch, float body_h) {
    float sc = ui_s();
    ImVec2_c avail = igGetContentRegionAvail();
    bool stacked = touch && avail.x < 900.0f * sc;
    if (!stacked) {
        float left = avail.x * 0.34f, mid = avail.x * 0.38f;
        if (igBeginChild_Str("##rfleft", V2(left, body_h), ImGuiChildFlags_None, 0)) {
            float w = igGetContentRegionAvail().x;
            source_part(app, w, touch);
            target_part(app, w);
            expr_list(app, fmaxf(120.0f * sc, igGetContentRegionAvail().y), touch);
        }
        igEndChild();
        igSameLine(0, -1);
        if (igBeginChild_Str("##rfmid", V2(mid, body_h), ImGuiChildFlags_None, 0)) expr_part(app, touch);
        igEndChild();
        igSameLine(0, -1);
        if (igBeginChild_Str("##rfopt", V2(0, body_h), ImGuiChildFlags_None, 0)) options_part(app, touch);
        igEndChild();
    } else {
        float w = igGetContentRegionAvail().x;
        source_part(app, w, touch);
        target_part(app, w);
        options_part(app, touch);
        expr_list(app, 260.0f * sc, touch);
        expr_part(app, touch);
    }
}
