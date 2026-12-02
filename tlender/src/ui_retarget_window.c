// The Retarget window (plan RG, item RG7: the intuitive retarget, PC and Mobile). Opened from Object > Animation >
// Retarget..., Pose > Animation > Retarget..., the Retarget panel, and by itself when a clip of motion (an RGB MoCap
// FBX, a BVH, an animated skeleton without a mesh) is imported or dropped on the window.
//
//   Source (an armature with a clip in the scene, or "Open FBX/BVH..." from the disk) -> Target (the character).
//   Both are mapped by themselves (a remembered map, the library of skeletons, else the analyzer). A human silhouette
//   for each side shows every role in its state (green mapped, yellow in doubt, red missing); a click on a role and
//   then on a bone (in the list or in the 3D view, in Pose Mode) corrects it; each side mirrors left/right and saves
//   or loads its .tlmap. The rests are aligned by the retarget itself (T x A), "Compare rest" shows it. The live
//   preview poses the target at the frame shown (the timeline or the window's scrub), with the feet planned over the
//   clip as the bake plans them. Options: the mode, the scale by the legs, in place, the feet held by the contacts,
//   the hands, the fingers, the floor, an adjustment per bone. "Bake" into a new action or a new layer; a batch bakes
//   several clips of the source.
//
// It does not depend on Preferences > Animation > Pose and motion. On a touch screen it fills the window and its
// parts are stacked, with bigger targets. The work without the window is retarget_job.c (tested by
// tlender_tests rg-window); every button is a function the in-app test calls.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "io_bvh.h"
#include "io_formats.h"
#include "platform.h"
#include "pose_ref.h"
#include "pose_rigout.h"
#include "retarget.h"
#include "retarget_face.h"
#include "retarget_job.h"
#include "skeleton_lib.h"
#include "ui.h"

#define RW_BATCH_MAX 256

static struct {
    bool open;
    int draws;
    int role;            // the selected role (CR_NONE: none)
    int side;            // whose bone a pick gives the role: 0 the source, 1 the target
    int seen_active[2];  // the active bone of each side when the pick began (a new one is the user's pick in the 3D view)
    char filter[64];
    bool preview_wanted; // the preview starts by itself when both sides are ready (off once the user turns it off)
    int preview_pair[2]; // the pair the preview was started for
    bool importing;      // an import of the window's own: the import's offer is not taken twice
    bool batch_open;
    unsigned char batch_pick[RW_BATCH_MAX];
    int last_batch;      // clips baked by the last batch
    bool compact;        // only the preview, the scrub and Bake (the 3D view in sight)
    bool force_phone;    // the in-app test: the phone's layout (one column) on any screen
    bool restore;        // the full size comes back next frame (PC)
    float full_w, full_h;
    int area_frame;      // the ImGui frame an ED_RETARGET area last drew in (the editor counts as open while shown)
    int tab;             // 0 the body, 1 the face (onda RG 3), 2 "Configurar rig"
} g_win = { .role = CR_NONE, .seen_active = { -1, -1 }, .preview_wanted = true, .preview_pair = { -1, -1 } };

static bool touch_ui(App* app) { return platform_touch_screen() || app->prefs.touch_size > 1.15f; }

static Armature* side_armature(App* app, int side) {
    RetargetJob* j = ui_retarget_job(app);
    int o = side ? j->dst : j->src;
    Scene* s = &app->scene;
    return o >= 0 && o < s->object_count ? object_armature(s, &s->objects[o]) : NULL;
}
static int side_object(App* app, int side) {
    RetargetJob* j = ui_retarget_job(app);
    return side ? j->dst : j->src;
}

bool ui_retarget_window_is_open(void) { return g_win.open || (g_win.area_frame > 0 && igGetFrameCount() - g_win.area_frame <= 2); }
int ui_retarget_window_draw_count(void) { return g_win.draws; }
void ui_retarget_window_select_role(int role) { g_win.role = role > CR_NONE && role < CR_COUNT ? role : CR_NONE; }
int ui_retarget_window_role(void) { return g_win.role; }
void ui_retarget_window_pick_side(int side) { g_win.side = side ? 1 : 0; }
void ui_retarget_window_force_phone(bool on) { g_win.force_phone = on; }
void ui_retarget_window_set_tab(int tab) { g_win.tab = tab >= 0 && tab <= 2 ? tab : 0; }
int ui_retarget_window_tab(void) { return g_win.tab; }
void ui_retarget_window_set_compact(bool on) {
    if (on == g_win.compact) return;
    g_win.compact = on;
    g_win.restore = !on;
}

static void seen_now(App* app) {
    for (int k = 0; k < 2; k++) {
        Armature* a = side_armature(app, k);
        g_win.seen_active[k] = a ? a->active : -1;
    }
}

// The editor shown on the PC: an ED_RETARGET area of this workspace, an open floating one, or a new floating window at
// the right of the screen (the 3D view free on the left). A touch screen keeps its own window (the layouts for phones).
static void show_host(App* app) {
    if (platform_touch_screen() || app->prefs.touch_size > 1.15f || g_win.force_phone) { // (the in-app test's phone too)
        g_win.open = true;
        return;
    }
    Screen* sc = app_screen(app);
    for (int n = 0; sc && n < SCREEN_MAX_NODES; n++)
        if (sc->n[n].used && sc->n[n].split == SPLIT_NONE && sc->n[n].editor == ED_RETARGET) return;
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].editor == ED_RETARGET) {
            app->floats[i].raise = true;
            return;
        }
    ImGuiViewport* vp = igGetMainViewport();
    float sc_ = ui_s(), w = fminf(1100.0f * sc_, vp->WorkSize.x * 0.62f), h = fminf(760.0f * sc_, vp->WorkSize.y * 0.86f);
    float r[4] = { vp->WorkPos.x + vp->WorkSize.x - w - 16.0f * sc_, vp->WorkPos.y + 40.0f * sc_, w, h };
    if (app_float_open(app, ED_RETARGET, NULL, r) < 0) g_win.open = true; // no room for another floating window
}

void ui_retarget_window_open(App* app, int src_object, int dst_object) {
    Scene* s = &app->scene;
    show_host(app);
    g_win.preview_wanted = true;
    RetargetJob* j = ui_retarget_job(app);
    if (src_object >= 0) ui_retarget_choose_source(app, src_object);
    else if (j->src >= 0 && (j->src >= s->object_count || !object_armature(s, &s->objects[j->src]))) ui_retarget_choose_source(app, -1);
    if (dst_object >= 0) ui_retarget_choose_target(app, dst_object);
    else if (j->dst < 0 || j->dst >= s->object_count || j->dst == j->src || !object_armature(s, &s->objects[j->dst])) {
        int guess = j->src >= 0 ? rtjob_suggest_target(s, j->src) : -1;
        ui_retarget_choose_target(app, guess);
    }
    seen_now(app);
}

void ui_retarget_window_close(App* app) {
    if (ui_retarget_preview_on()) ui_retarget_preview(app, ui_retarget_preview_target(), false);
    g_win.open = false;
    g_win.role = CR_NONE;
}

void ui_retarget_menu_open(App* app) {
    Scene* s = &app->scene;
    int a = s->active >= 0 && s->active < s->object_count && object_armature(s, &s->objects[s->active]) ? s->active : -1;
    if (a >= 0 && rtjob_is_mocap_clip(s, a)) ui_retarget_window_open(app, a, -1);
    else ui_retarget_window_open(app, a == ui_retarget_job(app)->src ? -1 : -1, a);
}

bool ui_retarget_window_offer(App* app, int first_new) {
    Scene* s = &app->scene;
    if (g_win.importing) return false;
    // the other in-app tests import animated files and check the scene as it was: no window, no preview for them
    const char* smoke = getenv("TLENDER_SMOKE");
    if (smoke && smoke[0] && strcmp(smoke, "rgretarget") != 0) return false;
    for (int i = first_new < 0 ? 0 : first_new; i < s->object_count; i++) {
        if (!rtjob_is_mocap_clip(s, i)) continue;
        ui_retarget_window_open(app, i, -1);
        app_set_status(app, TR("Movimento importado (%s): escolha o personagem de destino na janela Retarget"), s->objects[i].name);
        return true;
    }
    return false;
}

// --- Opening a clip from the disk ---------------------------------------------------------------------------------------------

static bool has_ext(const char* path, const char* ext) {
    size_t n = strlen(path), e = strlen(ext);
    if (n <= e || path[n - e - 1] != '.') return false;
    for (size_t k = 0; k < e; k++)
        if ((path[n - e + k] | 32) != ext[k]) return false;
    return true;
}

static void file_stem(const char* path, char* out, size_t cap) {
    const char* slash = strrchr(path, '/');
    const char* back = strrchr(path, '\\');
    if (back && (!slash || back > slash)) slash = back;
    snprintf(out, cap, "%s", slash ? slash + 1 : path);
    char* dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

static int import_bvh(App* app, const char* path) {
    Scene* s = &app->scene;
    BvhClip clip;
    char err[256] = "";
    if (!bvh_load_file(path, &clip, err, sizeof err)) {
        app_set_status(app, "%s", err);
        return -1;
    }
    BvhSide side;
    bool has_side = bvh_side_load(path, &side);
    BvhImportOptions opt;
    memset(&opt, 0, sizeof opt);
    opt.frame_start = s->frame_start > 0 ? s->frame_start : 1;
    char stem[128];
    file_stem(path, stem, sizeof stem);
    int o = bvh_import(s, &clip, &opt, stem);
    Armature* a = o >= 0 ? object_armature(s, &s->objects[o]) : NULL;
    if (a) {
        // the JSON beside it names the skeleton: its ready map
        int known = has_side && side.skeleton[0] ? skellib_from_code(side.skeleton) : -1;
        CharMap* m = known >= 0 ? armature_charmap_ensure(a) : NULL;
        if (m && skellib_map(known, a, m) <= 0) armature_charmap_remove(a);
        ui_retarget_set_contacts(o, has_side ? side.contacts : NULL, opt.frame_start, has_side ? side.contact_frames : 0);
        if (s->frame_end < opt.frame_start + clip.frame_count - 1) s->frame_end = opt.frame_start + clip.frame_count - 1;
        app_evaluate(app);
        undo_push(app, N_("Importar BVH"));
    } else app_set_status(app, "%s", TR("BVH: não foi possível criar a armature"));
    bvh_side_free(&side);
    bvh_free(&clip);
    return a ? o : -1;
}

int ui_retarget_window_open_file(App* app, const char* path) {
    Scene* s = &app->scene;
    if (!path || !path[0]) return -1;
    int first = s->object_count, src = -1;
    g_win.importing = true;
    if (has_ext(path, "bvh")) src = import_bvh(app, path);
    else {
        const IoFormat* f = io_format_for_path(path);
        IoImportOptions o;
        if (f) io_format_defaults(f, &o, NULL);
        char report[512];
        if (f && f->import_file && app_import_format(app, f->id, path, &o, NULL, report, sizeof report))
            for (int i = first; i < s->object_count && src < 0; i++)
                if (object_armature(s, &s->objects[i])) src = i;
        if (src < 0 && f) app_set_status(app, TR("Retarget: %s não trouxe nenhuma armature"), path);
    }
    g_win.importing = false;
    if (src < 0) return -1;
    ui_retarget_window_open(app, src, -1);
    return src;
}

// --- Editing a side's map ---------------------------------------------------------------------------------------------------------

bool ui_retarget_window_pick_bone(App* app, int side, int bone) {
    Armature* a = side_armature(app, side);
    if (!a || g_win.role <= CR_NONE || bone >= a->bone_count) return false;
    CharMap* m = armature_charmap_ensure(a);
    if (!m || !charmap_assign(m, a, g_win.role, bone)) return false;
    char label[64];
    charrole_label(g_win.role, label, sizeof label);
    undo_push(app, bone >= 0 ? N_("Escolher osso do papel") : N_("Limpar papel"));
    if (bone >= 0) app_set_status(app, "%s: %s", label, a->bones[bone].name);
    else app_set_status(app, TR("%s: sem osso"), label);
    seen_now(app);
    ui_retarget_preview_refresh(app, false);
    return true;
}

int ui_retarget_window_mirror(App* app, int side, int from_side) {
    Armature* a = side_armature(app, side);
    if (!a || !a->charmap) return 0;
    int n = charmap_mirror_side(a->charmap, a, from_side);
    if (n) {
        undo_push(app, N_("Espelhar papéis"));
        ui_retarget_preview_refresh(app, false);
    }
    app_set_status(app, TR("%d papéis espelhados para o outro lado"), n);
    return n;
}

int ui_retarget_window_clear_map(App* app, int side) {
    Scene* s = &app->scene;
    int n = 0;
    for (int k = 0; k < 2; k++) {
        if (side != 2 && side != k) continue;
        Armature* a = side_armature(app, k);
        if (!a || !a->charmap) continue;
        n += charmap_mapped_count(a->charmap);
        charmap_clear(a->charmap);
        charpose_update(a, a->charmap);
    }
    if (!n) {
        app_set_status(app, "%s", TR("Retarget: nenhum papel para limpar"));
        return 0;
    }
    undo_push(app, N_("Limpar mapa do retarget"));
    // nothing left to follow: the preview stops (the next map starts it again)
    RetargetJob* j = ui_retarget_job(app);
    if (ui_retarget_preview_on() && !rtjob_ready(j, s)) ui_retarget_preview(app, j->dst, false);
    g_win.preview_pair[0] = g_win.preview_pair[1] = -1;
    ui_retarget_preview_refresh(app, false);
    app_set_status(app, TR("Retarget: %d papéis sem osso (Ctrl+Z desfaz)"), n);
    return n;
}

static void save_map(App* app, int side) {
    Armature* a = side_armature(app, side);
    char path[TL_PATH_MAX] = "";
    if (!a || !a->charmap || !platform_file_dialog_ext(app->window, true, TR("Mapa de personagem"), "tlmap", path, sizeof path)) return;
    ui_charmap_screen_save(app, a, path);
}

static void load_map(App* app, int side) {
    Armature* a = side_armature(app, side);
    char path[TL_PATH_MAX] = "";
    if (!a || !platform_file_dialog_ext(app->window, false, TR("Mapa de personagem"), "tlmap", path, sizeof path)) return;
    CharMap* loaded = charmap_new();
    char err[256] = "";
    if (loaded && charmap_load_file(loaded, path, err, sizeof err)) {
        int dropped = charmap_validate(loaded, a);
        CharMap* m = armature_charmap_ensure(a);
        if (m) {
            *m = *loaded;
            charpose_update(a, m);
            undo_push(app, N_("Carregar mapa de personagem"));
            app_set_status(app, TR("Mapa carregado: %d papéis (%d sem osso neste rig)"), charmap_mapped_count(m), dropped);
            ui_retarget_preview_refresh(app, false);
        }
    } else app_set_status(app, "%s", err);
    charmap_free(loaded);
}

// --- Bake ------------------------------------------------------------------------------------------------------------------------

int ui_retarget_window_bake(App* app, RetargetReport* rep) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    if (rep) memset(rep, 0, sizeof *rep);
    bool face_only = !rtjob_ready(j, s) && ui_retarget_face_ready(app);
    if (!rtjob_ready(j, s) && !face_only) {
        app_set_status(app, "%s", TR("Retarget: escolha a origem e o destino"));
        return 0;
    }
    bool was = ui_retarget_preview_on();
    if (was) ui_retarget_preview(app, j->dst, false);
    bool face_was = ui_retarget_face_live_on();
    ui_retarget_face_test(app, 0.0f);
    ui_retarget_face_live(app, false);
    int first = 0, count = 0;
    const unsigned char* c = ui_retarget_contacts(j->src, &first, &count);
    RetargetReport local;
    int layer = -1, action = -1;
    int frames = rtjob_bake(j, s, c, first, count, &local, &layer, &action);
    if (!frames) {
        app_set_status(app, "%s", TR("Retarget: nada foi feito"));
        if (was) ui_retarget_preview(app, j->dst, true);
        if (face_was) ui_retarget_face_live(app, true);
        return 0;
    }
    const RtfBakeReport* fr = rtjob_last_face_bake();
    ui_retarget_set_last_report(&local, layer, action);
    if (rep) *rep = local;
    g_win.preview_wanted = false; // the keys show the motion now
    app_evaluate(app);
    undo_push(app, j->bake_to == RTJ_BAKE_NEW_LAYER ? N_("Retarget para uma camada") : N_("Retarget para uma ação nova"));
    char st[256];
    if (face_only) snprintf(st, sizeof st, TR("Retarget do rosto: %d quadros, %d keys"), fr->frames, fr->keys);
    else if (layer >= 0) snprintf(st, sizeof st, TR("Retarget: %d quadros, %d ossos com keys na camada %s"), frames, local.bones_keyed, s->layers[layer].name);
    else snprintf(st, sizeof st, TR("Retarget: %d quadros, %d ossos com keys na ação %s"), frames, local.bones_keyed, s->actions[action].name);
    if (!face_only && fr->frames > 0) app_set_status(app, TR("%s; rosto: %d quadros, %d keys"), st, fr->frames, fr->keys);
    else app_set_status(app, "%s", st);
    return frames;
}

int ui_retarget_window_bake_batch(App* app, const int* actions, int count) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    if (!rtjob_ready(j, s) || count <= 0) return 0;
    if (ui_retarget_preview_on()) ui_retarget_preview(app, j->dst, false);
    int* out = malloc(sizeof *out * (size_t)count);
    if (!out) return 0;
    RetargetReport last;
    int done = rtjob_bake_batch(j, s, actions, count, out, &last);
    free(out);
    g_win.last_batch = done;
    if (done) {
        ui_retarget_set_last_report(&last, -1, s->objects[j->dst].layer_action[0]);
        g_win.preview_wanted = false;
        app_evaluate(app);
        undo_push(app, N_("Retarget em lote"));
    }
    app_set_status(app, TR("Retarget em lote: %d de %d clipes em ações novas"), done, count);
    return done;
}

// --- Drawing -----------------------------------------------------------------------------------------------------------------------

static void role_tooltip(App* app, int side, int role) {
    char label[64];
    charrole_label(role, label, sizeof label);
    Armature* a = side_armature(app, side);
    const CharRoleMap* rm = a && a->charmap ? &a->charmap->roles[role] : NULL;
    int st = rtjob_role_state(&app->scene, side_object(app, side), side_object(app, !side), role);
    if (rm && rm->bone[0])
        igSetItemTooltip("%s: %s\n%s  (%.0f%%, %s)", label, TR(rtjob_role_state_name(st)), rm->bone, 100.0 * (double)rm->confidence,
                         TR(charmap_source_name(rm->source)));
    else igSetItemTooltip("%s: %s", label, TR(rtjob_role_state_name(st)));
}

// One side's silhouette: a dot per role in the color of its state; a click selects the role (and this side for the
// pick). The selected role is ringed on both sides.
static void draw_silhouette(App* app, int side, ImVec2_c size, float dot) {
    Scene* s = &app->scene;
    int obj = side_object(app, side), other = side_object(app, !side);
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c o = igGetCursorScreenPos();
    // the places are in a unit square, the figure is taller than wide: stretched up to 1.45 times its width
    float sx = fminf(size.x, size.y), sy = fminf(size.y, sx * 1.45f), sc = ui_s();
    float ox = o.x + (size.x - sx) * 0.5f, oy = o.y + (size.y - sy) * 0.5f;
    bool active_side = g_win.side == side && g_win.role > CR_NONE;
    ImDrawList_AddRectFilled(dl, o, V2(o.x + size.x, o.y + size.y), theme_with_alpha(g_theme.text, active_side ? 0.08f : 0.04f), 6.0f * sc, 0);
    for (int r = CR_HIPS; r < CR_COUNT; r++) {
        int p = charrole_parent(r);
        if (p == CR_NONE || p == CR_ROOT || charrole_is_twist(r) || r == CR_JAW || r == CR_EYE_L || r == CR_EYE_R) continue;
        if (charrole_is_finger(r) && !charrole_is_finger(p)) continue; // the hands are drawn apart from the body
        float x0, y0, x1, y1;
        charmap_silhouette_place(CSIL_HUMAN, r, &x0, &y0);
        charmap_silhouette_place(CSIL_HUMAN, p, &x1, &y1);
        ImDrawList_AddLine(dl, V2(ox + x0 * sx, oy + y0 * sy), V2(ox + x1 * sx, oy + y1 * sy), theme_with_alpha(g_theme.text, 0.25f), 4.0f * sc);
    }
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        if (charrole_is_twist(r)) continue;
        float x, y;
        if (!charmap_silhouette_place(CSIL_HUMAN, r, &x, &y)) continue;
        bool small = charrole_is_finger(r) || r == CR_EYE_L || r == CR_EYE_R || r == CR_JAW;
        float rad = (small ? 0.6f : 1.0f) * dot * sc;
        ImVec2_c c = V2(ox + x * sx, oy + y * sy);
        igSetCursorScreenPos(V2(c.x - rad - 2.0f, c.y - rad - 2.0f));
        igPushID_Int(side * 1000 + r);
        bool click = igInvisibleButton("##role", V2(2.0f * rad + 4.0f, 2.0f * rad + 4.0f), 0);
        bool hot = igIsItemHovered(0);
        role_tooltip(app, side, r);
        igPopID();
        if (click) {
            g_win.role = r, g_win.side = side;
            seen_now(app);
        }
        int st = rtjob_role_state(s, obj, other, r);
        ImDrawList_AddCircleFilled(dl, c, rad, rtjob_role_color(st), 16);
        if (rtjob_has_offset(ui_retarget_job(app), r) && side == 1) ImDrawList_AddCircle(dl, c, rad + 1.5f * sc, COL32(120, 170, 255, 255), 16, 1.5f * sc);
        if (r == g_win.role) ImDrawList_AddCircle(dl, c, rad + 3.0f * sc, COL32(255, 255, 255, 235), 20, 2.0f * sc);
        else if (hot) ImDrawList_AddCircle(dl, c, rad + 2.0f * sc, theme_with_alpha(g_theme.text, 0.6f), 20, 1.0f * sc);
    }
    igSetCursorScreenPos(o);
    igDummy(size);
}

static void object_combo(App* app, const char* id, int side) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    int cur = side ? j->dst : j->src, other = side ? j->src : j->dst;
    const char* shown = cur >= 0 && cur < s->object_count ? s->objects[cur].name : TR("(nenhuma)");
    if (igBeginCombo(id, shown, 0)) {
        for (int i = 0; i < s->object_count; i++) {
            if (i == other || !object_armature(s, &s->objects[i])) continue;
            igPushID_Int(i);
            char row[160];
            snprintf(row, sizeof row, "%s%s", s->objects[i].name, rtjob_is_mocap_clip(s, i) ? TR("  (movimento)") : "");
            if (igSelectable_Bool(row, i == cur, 0, V2(0, 0))) {
                if (side) ui_retarget_choose_target(app, i);
                else ui_retarget_choose_source(app, i);
                g_win.preview_wanted = true;
                seen_now(app);
            }
            igPopID();
        }
        igEndCombo();
    }
}

static const char* rest_text(const Armature* a, char* buf, size_t cap) {
    const CharMap* m = a ? a->charmap : NULL;
    if (!m) snprintf(buf, cap, "-");
    else if (m->rest_pose == CRP_T || m->rest_pose == CRP_A)
        snprintf(buf, cap, "%s (%.0f°)", TR(charpose_name(m->rest_pose)), 0.5 * (double)(m->rest_arm_angle[0] + m->rest_arm_angle[1]));
    else snprintf(buf, cap, "%s", TR(charpose_name(m->rest_pose)));
    return buf;
}

// The header of a side: the object, its counts of roles by state, its rest.
static void side_header(App* app, int side, float w) {
    Scene* s = &app->scene;
    int obj = side_object(app, side);
    igTextUnformatted(side ? TR("Destino (o personagem)") : TR("Origem (o movimento)"), NULL);
    float bw = side ? 0.0f : igCalcTextSize(TR("Abrir FBX/BVH..."), NULL, false, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x;
    igSetNextItemWidth(side ? w : w - bw - igGetStyle()->ItemSpacing.x);
    object_combo(app, side ? "##rwdst" : "##rwsrc", side);
    if (!side) {
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Abrir FBX/BVH..."), V2(bw, 0))) {
            char path[TL_PATH_MAX] = "";
            if (platform_file_dialog_ext(app->window, false, TR("Movimento (FBX ou BVH)"), "fbx;bvh", path, sizeof path)) ui_retarget_window_open_file(app, path);
        }
        igSetItemTooltip("%s", TR("Importa um FBX (do RGB MoCap, do Mixamo...) ou um BVH do disco e usa a armature dele como origem."));
    }
    if (obj < 0) {
        igTextDisabled("%s", side ? TR("Escolha o personagem que recebe o movimento.") : TR("Escolha a armature com o movimento."));
        return;
    }
    int counts[RTJ_ROLE_STATE_COUNT];
    rtjob_role_counts(s, obj, side_object(app, !side), counts);
    igTextColored((ImVec4_c){ 0.35f, 0.78f, 0.43f, 1.0f }, "%d", counts[RTJ_ROLE_OK]);
    igSetItemTooltip("%s", TR("Papéis mapeados"));
    igSameLine(0, 4.0f * ui_s());
    igTextColored((ImVec4_c){ 0.92f, 0.76f, 0.27f, 1.0f }, "%d", counts[RTJ_ROLE_DOUBT]);
    igSetItemTooltip("%s", TR("Papéis em dúvida"));
    igSameLine(0, 4.0f * ui_s());
    igTextColored((ImVec4_c){ 0.88f, 0.31f, 0.31f, 1.0f }, "%d", counts[RTJ_ROLE_MISSING]);
    igSetItemTooltip("%s", TR("Papéis faltando"));
    igSameLine(0, 10.0f * ui_s());
    char rb[64];
    igTextDisabled(TR("Repouso: %s"), rest_text(side_armature(app, side), rb, sizeof rb));
}

static void side_buttons(App* app, int side, float w, bool touch) {
    float bw = (w - igGetStyle()->ItemSpacing.x) * 0.5f, h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    Armature* a = side_armature(app, side);
    igBeginDisabled(!a);
    igPushID_Int(side);
    if (igButton(TR("Espelhar E > D"), V2(bw, h))) ui_retarget_window_mirror(app, side, 1);
    igSetItemTooltip("%s", TR("Cada papel do lado esquerdo dá ao lado direito o osso espelhado (pelo nome do osso, ou pelo lugar dele)."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Espelhar D > E"), V2(bw, h))) ui_retarget_window_mirror(app, side, 2);
    if (igButton(TR("Salvar mapa..."), V2(bw, h))) save_map(app, side);
    igSetItemTooltip("%s", TR("Grava o mapa deste lado num arquivo .tlmap, para usar em rigs com os mesmos nomes de ossos."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Carregar mapa..."), V2(bw, h))) load_map(app, side);
    igBeginDisabled(!a || !a->charmap || charmap_mapped_count(a->charmap) == 0); // no armature on this side yet: off
    if (ui_button(TR("Limpar mapa"), ICON_TRASH, w)) ui_retarget_window_clear_map(app, side);
    igEndDisabled();
    igSetItemTooltip("%s", side ? TR("Tira o osso de todos os papéis do personagem: nenhuma parte fica ligada ao movimento. Ctrl+Z desfaz.")
                                : TR("Tira o osso de todos os papéis do movimento: nenhuma parte fica ligada ao personagem. Ctrl+Z desfaz."));
    igPopID();
    igEndDisabled();
}

// The selected role: its bone on each side, the pick, the list of the picking side's bones, the adjustment per bone.
static void draw_role(App* app, bool touch) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    igSeparatorText(TR("Papel selecionado"));
    if (g_win.role <= CR_NONE) {
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Clique num ponto de uma das silhuetas para ver e corrigir o osso daquele papel."));
        igPopTextWrapPos();
        return;
    }
    char label[64];
    charrole_label(g_win.role, label, sizeof label);
    igText("%s", label);
    for (int side = 0; side < 2; side++) {
        Armature* a = side_armature(app, side);
        const CharRoleMap* rm = a && a->charmap ? &a->charmap->roles[g_win.role] : NULL;
        int st = rtjob_role_state(s, side_object(app, side), side_object(app, !side), g_win.role);
        ImU32 c = rtjob_role_color(st);
        ImVec4_c col = { (float)(c & 255) / 255.0f, (float)(c >> 8 & 255) / 255.0f, (float)(c >> 16 & 255) / 255.0f, 1.0f };
        igPushID_Int(side);
        if (igRadioButton_Bool(side ? TR("Destino") : TR("Origem"), g_win.side == side)) {
            g_win.side = side;
            seen_now(app);
        }
        igSameLine(0.0f, -1.0f);
        igTextColored(col, "%s", rm && rm->bone[0] ? rm->bone : TR("(sem osso)"));
        igPopID();
    }
    Armature* a = side_armature(app, g_win.side);
    if (!a) return;
    // a bone made active in the 3D view since the pick began is the pick
    if (a->active >= 0 && a->active != g_win.seen_active[g_win.side]) ui_retarget_window_pick_bone(app, g_win.side, a->active);
    float w = igGetContentRegionAvail().x, bw = (w - igGetStyle()->ItemSpacing.x) * 0.5f, h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    if (igButton(TR("Escolher na vista 3D"), V2(bw, h))) {
        int o = side_object(app, g_win.side);
        if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
        scene_select_only(s, o);
        app_set_mode(app, MODE_POSE);
        seen_now(app);
        app_set_status(app, TR("Clique no osso de %s na vista 3D"), label);
    }
    igSetItemTooltip("%s", TR("Põe esta armature em Modo Pose: o osso em que você clicar na vista 3D vira o osso do papel selecionado."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Limpar papel"), V2(bw, h))) ui_retarget_window_pick_bone(app, g_win.side, -1);
    igSetNextItemWidth(-1.0f);
    igInputTextWithHint("##rwfilter", TR("Buscar osso"), g_win.filter, sizeof g_win.filter, 0, NULL, NULL);
    float list_h = touch ? 220.0f * ui_s() : fmaxf(110.0f * ui_s(), igGetContentRegionAvail().y - igGetFrameHeightWithSpacing() * 5.5f);
    if (igBeginChild_Str("##rwbones", V2(0, list_h), ImGuiChildFlags_Borders, 0)) {
        const CharMap* m = a->charmap;
        for (int b = 0; b < a->bone_count; b++) {
            const char* name = a->bones[b].name;
            if (g_win.filter[0]) {
                bool hit = false;
                size_t fl = strlen(g_win.filter);
                for (const char* p = name; *p && !hit; p++) {
                    size_t k = 0;
                    while (k < fl && p[k] && ((p[k] | 32) == (g_win.filter[k] | 32))) k++;
                    hit = k == fl;
                }
                if (!hit) continue;
            }
            int role = m ? charmap_role_of_bone(m, name) : CR_NONE;
            char row[160];
            if (role != CR_NONE) {
                char rl[64];
                charrole_label(role, rl, sizeof rl);
                snprintf(row, sizeof row, "%s    [%s]", name, rl);
            } else snprintf(row, sizeof row, "%s", name);
            igPushID_Int(b);
            if (role == CR_NONE) igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
            bool mine = m && charmap_bone(a, m, g_win.role) == b;
            if (igSelectable_Bool(row, mine, 0, V2(0, touch ? igGetFrameHeight() : 0.0f))) ui_retarget_window_pick_bone(app, g_win.side, b);
            if (role == CR_NONE) igPopStyleColor(1);
            igPopID();
        }
    }
    igEndChild();
    // the adjustment per bone (the target's)
    igSeparatorText(TR("Ajuste deste osso no destino"));
    float* e = j->params.role_offset[g_win.role];
    bool changed = false;
    changed |= ui_prop_slider_float(TR("Dobrar (X)"), &e[0], -90.0f, 90.0f, "%.1f°");
    changed |= ui_prop_slider_float(TR("Torcer (Y)"), &e[1], -90.0f, 90.0f, "%.1f°");
    changed |= ui_prop_slider_float(TR("Lado (Z)"), &e[2], -90.0f, 90.0f, "%.1f°");
    if (igButton(TR("Zerar ajuste"), V2(bw, h))) {
        rtjob_set_offset(j, g_win.role, 0, 0, 0);
        changed = true;
    }
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Zerar todos"), V2(bw, h))) {
        rtjob_clear_offsets(j);
        changed = true;
    }
    if (changed) ui_retarget_preview_refresh(app, true);
}

static void draw_options(App* app, bool touch) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    RetargetParams* p = &j->params;
    (void)touch;
    bool changed = false;
    igSeparatorText(TR("Opções"));
    static const char* modes[RETARGET_MODE_COUNT];
    for (int i = 0; i < RETARGET_MODE_COUNT; i++) modes[i] = TR(retarget_mode_name(i));
    changed |= ui_prop_combo(TR("Modo"), &p->mode, modes, RETARGET_MODE_COUNT);
    igSetItemTooltip("%s", TR("RGB MoCap: a conta do retarget do RGB MoCap (direção de repouso de cada osso, raiz pela perna, pés presos por IK). "
                              "Papéis: compara cada papel pela pose T e usa o solver de corpo inteiro."));
    bool auto_scale = p->scale <= 0.0f;
    if (ui_prop_check(TR("Escala pela perna"), &auto_scale)) {
        p->scale = auto_scale ? 0.0f : fmaxf(0.01f, ui_retarget_preview_scale() > 0.0f ? ui_retarget_preview_scale() : 1.0f);
        changed = true;
    }
    igSetItemTooltip("%s", TR("O quanto o quadril anda sai da razão entre o comprimento das pernas do destino e da origem. Desligado, use a escala abaixo."));
    if (!auto_scale) changed |= ui_prop_float(TR("Escala"), &p->scale, 0.005f, 0.01f, 100.0f, "%.3f");
    else if (ui_retarget_preview_scale() > 0.0f) {
        ui_prop_label("");
        igTextDisabled("x%.3f", (double)ui_retarget_preview_scale());
    }
    changed |= ui_prop_check(TR("No lugar"), &p->in_place);
    igSetItemTooltip("%s", TR("O quadril fica sobre o lugar dele no chão (sobe, desce e vira, mas não anda): bom para ciclos de jogo."));
    bool feet = p->foot_contact && p->ik_feet;
    igBeginDisabled(p->in_place);
    if (ui_prop_check(TR("Travar os pés pelos contatos"), &feet)) {
        p->foot_contact = p->ik_feet = feet;
        changed = true;
    }
    igEndDisabled();
    igSetItemTooltip("%s", TR("Um pé no chão fica preso onde pisou enquanto o contato dura, para não deslizar (contatos do arquivo ou achados pela altura e velocidade)."));
    static const char* hands[RTH_COUNT];
    for (int i = 0; i < RTH_COUNT; i++) hands[i] = TR(retarget_hands_name(i));
    changed |= ui_prop_combo(TR("Mãos"), &p->hands, hands, RTH_COUNT);
    igSetItemTooltip("%s", TR("Como a rotação deixar (FK), ou levadas por IK ao alcance da mão da origem a partir do ombro, ou ao lugar dela no espaço."));
    changed |= ui_prop_check(TR("Dedos"), &p->fingers);
    changed |= ui_prop_check(TR("Não atravessar o chão"), &p->floor_clamp);
    changed |= ui_prop_check(TR("Repouso da origem é o neutro"), &p->source_rest_neutral);
    igSetItemTooltip("%s", TR("Para o FBX do RGB MoCap (ligado sozinho): o repouso da origem é a postura natural da pessoa, as pernas contam como paralelas."));
    Armature* dc = side_armature(app, 1);
    if (dc && dc->charmap && poserig_is_control_rig(dc, dc->charmap)) {
        bool use_ik = !j->rig_to_fk; // the preview shows it too
        if (ui_prop_check(TR("Usar o IK do rig"), &use_ik)) {
            j->rig_to_fk = !use_ik;
            changed = true;
        }
        igSetItemTooltip("%s", TR("Desligado (o padrão): antes de gravar, os membros (e a coluna do auto-rig) que o rig tem em IK passam para FK, mantendo a pose, e todas as juntas recebem o movimento. Ligado: o movimento vai pelos controles de IK do rig (pés e mãos nos controles, joelhos e cotovelos pelo polo) e o que o rig não deixa posar fica como estava."));
    }
    if (changed) ui_retarget_preview_refresh(app, false);
    // the rests
    igSeparatorText(TR("Repouso"));
    char a[64], b[64];
    igTextWrapped(TR("Origem %s, destino %s: alinhados sozinhos pela direção de repouso de cada osso."), rest_text(side_armature(app, 0), a, sizeof a),
                  rest_text(side_armature(app, 1), b, sizeof b));
    bool cmp = ui_retarget_compare_on();
    igBeginDisabled(!ui_retarget_preview_on());
    if (ui_prop_check(TR("Comparar repouso"), &cmp)) ui_retarget_compare_rest(app, cmp);
    igEndDisabled();
    igSetItemTooltip("%s", TR("Mostra a origem no repouso dela e o destino no que o retarget faz dela: com o repouso alinhado, os membros dos dois apontam para o mesmo lado (uma origem em A põe o destino em A)."));
    if (cmp) {
        float mean;
        int role;
        float worst = ui_retarget_compare_result(&mean, &role);
        char rl[64] = "-";
        if (role > CR_NONE) charrole_label(role, rl, sizeof rl);
        igTextWrapped(TR("Membros do destino a %.1f° dos da origem em média (o maior: %.1f°, %s)."), (double)mean, (double)worst, rl);
    }
    (void)s;
}

static void draw_footer(App* app, bool touch) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    bool body = rtjob_ready(j, s), face_only = !body && ui_retarget_face_ready(app);
    bool ready = body || face_only;
    float sc = ui_s(), h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    if (!g_win.compact) igSeparator();
    if (igButton(g_win.compact ? TR("Expandir") : TR("Recolher"), V2(0, h))) {
        g_win.compact = !g_win.compact;
        g_win.restore = !g_win.compact;
    }
    igSetItemTooltip("%s", g_win.compact ? TR("Mostra a janela inteira de novo.") : TR("Deixa só a prévia, a barra do quadro e Assar, para ver o movimento na vista 3D."));
    igSameLine(0.0f, 12.0f * sc);
    igBeginDisabled(!ready);
    bool prev = ui_retarget_preview_on() || ui_retarget_face_live_on();
    if (igCheckbox(TR("Prévia ao vivo"), &prev)) {
        g_win.preview_wanted = prev;
        if (!prev) {
            ui_retarget_preview(app, ui_retarget_preview_target(), false);
            ui_retarget_face_live(app, false);
        } else if (body) ui_retarget_preview(app, j->dst, true);
        else ui_retarget_face_live(app, true);
    }
    igSetItemTooltip("%s", TR("O destino mostra a pose retargetada do quadro atual, sem keys. Arraste a barra ou toque a animação. Desligar devolve a pose de antes."));
    igSameLine(0.0f, 12.0f * sc);
    if (igButton(app->playing ? TR("Pausar") : TR("Tocar"), V2(0, h))) app->playing = !app->playing;
    igSameLine(0.0f, -1.0f);
    int f = s->frame_current;
    igSetNextItemWidth(fmaxf(120.0f * sc, igGetContentRegionAvail().x));
    int lo = j->frame_start, hi = j->frame_end > j->frame_start ? j->frame_end : j->frame_start + 1;
    if (ui_slider_int("##rwscrub", &f, lo, hi, TR("Quadro %d")) && f != s->frame_current) app_set_frame(app, f);
    igEndDisabled();
    // the range and the bake (not in the compact window: the bake only)
    if (g_win.compact) {
        igBeginDisabled(!ready);
        if (igButton(TR("Assar"), V2(-1.0f, h))) ui_retarget_window_bake(app, NULL);
        igEndDisabled();
        return;
    }
    float w3 = (igGetContentRegionAvail().x - 2.0f * igGetStyle()->ItemSpacing.x) / 3.0f;
    igSetNextItemWidth(w3);
    igDragInt("##rwstart", &j->frame_start, 1.0f, -100000, 100000, TR("Início %d"), 0);
    igSameLine(0.0f, -1.0f);
    igSetNextItemWidth(w3);
    igDragInt("##rwend", &j->frame_end, 1.0f, -100000, 100000, TR("Fim %d"), 0);
    igSameLine(0.0f, -1.0f);
    igSetNextItemWidth(w3);
    igDragInt("##rwstep", &j->step, 0.1f, 1, 100, TR("Passo %d"), 0);
    if (j->step < 1) j->step = 1;
    if (j->reference_frame) igTextDisabled("%s", TR("O quadro de referência do FBX do RGB MoCap (a pose de repouso) fica de fora."));
    static const char* to[RTJ_BAKE_COUNT];
    for (int i = 0; i < RTJ_BAKE_COUNT; i++) to[i] = TR(rtjob_bake_to_name(i));
    float bw = igCalcTextSize(TR("Assar"), NULL, false, -1.0f).x + 40.0f * sc;
    igSetNextItemWidth(igGetContentRegionAvail().x - bw - igGetStyle()->ItemSpacing.x);
    if (igBeginCombo("##rwbaketo", to[j->bake_to], 0)) {
        for (int i = 0; i < RTJ_BAKE_COUNT; i++)
            if (igSelectable_Bool(to[i], i == j->bake_to, 0, V2(0, 0))) j->bake_to = i;
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Ação nova: uma ação com as keys no lugar da que o destino tinha (a antiga fica no arquivo). Camada nova: uma camada por cima, "
                              "com o nome da origem."));
    igSameLine(0.0f, -1.0f);
    igBeginDisabled(!ready);
    if (igButton(TR("Assar"), V2(bw, h))) ui_retarget_window_bake(app, NULL);
    igEndDisabled();
    // the batch
    int nact = ready ? rtjob_source_actions(s, j->src, NULL, 0) : 0;
    if (nact > 1 && igCollapsingHeader_TreeNodeFlags(TR("Lote (vários clipes da origem)"), 0)) {
        int acts[RW_BATCH_MAX];
        int n = rtjob_source_actions(s, j->src, acts, RW_BATCH_MAX);
        if (n > RW_BATCH_MAX) n = RW_BATCH_MAX;
        int picked[RW_BATCH_MAX], np = 0;
        for (int k = 0; k < n; k++) {
            bool on = g_win.batch_pick[k] != 0;
            int a0 = 0, a1 = 0;
            rtjob_clip_range(s, j->src, acts[k], &a0, &a1);
            char row[160];
            snprintf(row, sizeof row, "%s  (%d-%d)", s->actions[acts[k]].name, a0, a1);
            igPushID_Int(k);
            if (igCheckbox(row, &on)) g_win.batch_pick[k] = on;
            igPopID();
            if (on) picked[np++] = acts[k];
        }
        igBeginDisabled(np == 0);
        char lbl[96];
        snprintf(lbl, sizeof lbl, TR("Assar %d clipes em ações novas"), np);
        if (igButton(lbl, V2(-1.0f, h))) ui_retarget_window_bake_batch(app, picked, np);
        igEndDisabled();
    }
    int layer, action;
    const RetargetReport* r = ui_retarget_last_report(&layer, &action);
    if (r) {
        igTextDisabled(TR("Último: %d quadros, %d ossos; pés presos %d e %d quadros, deslizam %.1f cm/s; %.2f ms por quadro"), r->frames, r->bones_keyed,
                       r->contact_frames[0], r->contact_frames[1], (double)(r->foot_slide * 100.0f), r->ms_per_frame);
    }
}

static void draw_content(App* app, bool touch);

// Every frame either host draws: the sides follow the scene, the preview starts by itself for a new pair
static void sync_job(App* app) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    // objects gone (undo, delete): the sides follow
    if (j->src >= s->object_count || (j->src >= 0 && !object_armature(s, &s->objects[j->src]))) j->src = -1;
    if (j->dst >= s->object_count || (j->dst >= 0 && !object_armature(s, &s->objects[j->dst]))) j->dst = -1;
    // the face is the target's (a target set by the job itself, an undo)
    if (j->dst >= 0 && ui_retarget_face(app)->dst != j->dst) ui_retarget_face_target_changed(app, j->dst);
    // the preview starts by itself for a new pair
    bool ready = rtjob_ready(j, s);
    if (ready && g_win.preview_wanted && !ui_retarget_preview_on() && (g_win.preview_pair[0] != j->src || g_win.preview_pair[1] != j->dst)) {
        g_win.preview_pair[0] = j->src, g_win.preview_pair[1] = j->dst;
        ui_retarget_preview(app, j->dst, true);
    }
}

// ED_RETARGET: the window's content inside an area (the editors' menu, a floating window, a workspace's area)
void ui_draw_retarget_editor(App* app, float x, float y, float w, float h) {
    static const ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                          ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!ui_area_begin(TR("Retarget"), "retarget_editor", x, y, w, h, flags)) {
        ui_area_end();
        return;
    }
    ui_area_header(app, TR("Retarget"));
    igSeparator();
    g_win.area_frame = igGetFrameCount();
    g_win.draws++;
    sync_job(app);
    bool compact = g_win.compact;
    g_win.compact = false; // an area has its own size: the whole window always
    draw_content(app, touch_ui(app));
    g_win.compact = compact;
    ui_area_end();
}

void ui_retarget_window_draw(App* app) {
    if (!g_win.open) return;
    sync_job(app);
    float sc = ui_s();
    bool touch = touch_ui(app) || g_win.force_phone;
    ImGuiViewport* vp = igGetMainViewport();
    ImVec2_c wp = vp->WorkPos, ws = vp->WorkSize;
    if (g_win.force_phone) { // a phone held upright: as wide as one, the whole height
        wp.x += ws.x - fminf(ws.x, 430.0f * sc);
        ws.x = fminf(ws.x, 430.0f * sc);
    }
    if (touch) igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, V2(10.0f * sc, 9.0f * sc));
    // the compact window: only the preview, the scrub and Bake (the 3D view whole to look at the motion)
    float compact_h = igGetFrameHeight() + igGetFrameHeightWithSpacing() * 2.0f + igGetStyle()->WindowPadding.y * 2.0f + (touch ? igGetFrameHeight() * 0.8f : 0.0f);
    if (touch) {
        // the 3D view stays in sight (the preview is there): the right side of a landscape screen, the bottom of a portrait one
        bool land = ws.x >= ws.y && !g_win.force_phone;
        ImVec2_c size = land ? V2(ws.x * 0.58f, g_win.compact ? compact_h : ws.y)
                             : V2(ws.x, g_win.compact ? compact_h : (g_win.force_phone ? ws.y : ws.y * 0.55f));
        igSetNextWindowPos(V2(wp.x + ws.x - size.x, wp.y + ws.y - size.y), ImGuiCond_Always, V2(0, 0));
        igSetNextWindowSize(size, ImGuiCond_Always);
    } else {
        // to the right of the screen, the 3D view free on the left
        float w = fminf(1100.0f * sc, ws.x * 0.62f), h = fminf(760.0f * sc, ws.y * 0.86f);
        igSetNextWindowSize(V2(w, h), ImGuiCond_FirstUseEver);
        igSetNextWindowPos(V2(wp.x + ws.x - w - 16.0f * sc, wp.y + 40.0f * sc), ImGuiCond_FirstUseEver, V2(0, 0));
        if (g_win.compact) igSetNextWindowSize(V2(g_win.full_w > 0 ? g_win.full_w : w, compact_h), ImGuiCond_Always);
        else if (g_win.restore) igSetNextWindowSize(V2(g_win.full_w, g_win.full_h), ImGuiCond_Always);
        g_win.restore = false;
    }
    bool open = true;
    char title[96];
    snprintf(title, sizeof title, "%s###retargetwindow", TR("Retarget"));
    if (igBegin(title, &open, ImGuiWindowFlags_NoCollapse | (touch ? ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize : 0))) {
        g_win.draws++;
        if (!g_win.compact) {
            ImVec2_c wsz = igGetWindowSize();
            g_win.full_w = wsz.x, g_win.full_h = wsz.y;
        }
        draw_content(app, touch);
    }
    igEnd();
    if (touch) igPopStyleVar(1);
    if (!open) ui_retarget_window_close(app);
}

// The profile bar and the two parts (Body, Face) on top of the window
static void draw_tabs(App* app, bool touch) {
    ui_retarget_profile_bar(app, touch);
    float h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    const char* names[3] = { TR("Corpo"), TR("Rosto"), TR("Configurar rig") };
    for (int t = 0; t < 3; t++) {
        if (t) igSameLine(0, 2.0f);
        bool on = g_win.tab == t;
        if (on) igPushStyleColor_U32(ImGuiCol_Button, igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f));
        char lbl[64];
        if (t == 1) {
            RtFace* f = ui_retarget_face(app);
            int c[RTF_EXPR_STATE_COUNT];
            rtface_counts(f, &app->scene, c);
            if (f->dst >= 0) snprintf(lbl, sizeof lbl, "%s (%d/52)###rwtab1", names[1], c[RTF_EXPR_OK] + c[RTF_EXPR_SUGGESTED]);
            else snprintf(lbl, sizeof lbl, "%s###rwtab1", names[1]);
        } else snprintf(lbl, sizeof lbl, "%s###rwtab%d", names[t], t);
        if (igButton(lbl, V2(fmaxf(120.0f * ui_s(), igCalcTextSize(names[t], NULL, false, -1.0f).x + 24.0f * ui_s()), h))) g_win.tab = t;
        if (on) igPopStyleColor(1);
    }
    const char* hint = g_win.tab == 2 ? TR("Como o movimento entra em cada membro do personagem: FK ou IK, controles, polo e chave IK/FK.")
                       : g_win.tab ? TR("Cada expressão do mocap numa shape key ou num osso/controle do personagem.")
                                   : TR("Cada papel do corpo num osso da origem e do destino.");
    igSameLine(0, 10.0f * ui_s());
    if (igCalcTextSize(hint, NULL, false, -1).x < igGetContentRegionAvail().x) igTextDisabled("%s", hint); // not on a phone
    else igNewLine();
}

static void draw_content(App* app, bool touch) {
    float sc = ui_s();
    {
        if (!g_win.compact) draw_tabs(app, touch);
        ImVec2_c avail = igGetContentRegionAvail();
        bool stacked = touch && avail.x < 900.0f * sc;
        float dot = touch ? 11.0f : 7.0f;
        if (g_win.compact) draw_footer(app, touch);
        else if (g_win.tab == 2 && !stacked) {
            float footer = igGetFrameHeightWithSpacing() * (touch ? 6.5f : 5.0f);
            ui_retarget_rig_draw(app, touch, avail.y - footer);
            draw_footer(app, touch);
        } else if (g_win.tab == 2) {
            if (igBeginChild_Str("##rwrigall", V2(0, 0), ImGuiChildFlags_None, 0)) {
                ui_retarget_rig_draw(app, touch, 0.0f);
                draw_footer(app, touch);
            }
            igEndChild();
        } else if (g_win.tab == 1 && !stacked) {
            float footer = igGetFrameHeightWithSpacing() * (touch ? 6.5f : 5.0f);
            ui_retarget_face_draw(app, touch, avail.y - footer);
            draw_footer(app, touch);
        } else if (g_win.tab == 1) {
            if (igBeginChild_Str("##rwfaceall", V2(0, 0), ImGuiChildFlags_None, 0)) {
                ui_retarget_face_draw(app, touch, 0.0f);
                draw_footer(app, touch);
            }
            igEndChild();
        } else if (!stacked) {
            // left: the two silhouettes side by side; middle: the role and the bones; right: the options; below: preview and bake
            float footer = igGetFrameHeightWithSpacing() * (touch ? 6.5f : 5.0f);
            float body = avail.y - footer;
            float left = avail.x * 0.44f, mid = avail.x * 0.28f;
            if (igBeginChild_Str("##rwpair", V2(left, body), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) {
                float half = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
                for (int side = 0; side < 2; side++) {
                    if (side) igSameLine(0.0f, -1.0f);
                    igPushID_Int(side);
                    if (igBeginChild_Str("##side", V2(half, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) {
                        float w = igGetContentRegionAvail().x;
                        side_header(app, side, w);
                        float rows = 2.0f * ((touch ? igGetFrameHeight() * 1.4f : igGetFrameHeight()) + igGetStyle()->ItemSpacing.y);
                        float sil = igGetContentRegionAvail().y - rows - igGetStyle()->ItemSpacing.y;
                        draw_silhouette(app, side, V2(w, fmaxf(80.0f * sc, sil)), dot);
                        side_buttons(app, side, w, touch);
                    }
                    igEndChild();
                    igPopID();
                }
            }
            igEndChild();
            igSameLine(0.0f, -1.0f);
            if (igBeginChild_Str("##rwrole", V2(mid, body), ImGuiChildFlags_None, 0)) draw_role(app, touch);
            igEndChild();
            igSameLine(0.0f, -1.0f);
            if (igBeginChild_Str("##rwopt", V2(0, body), ImGuiChildFlags_None, 0)) draw_options(app, touch);
            igEndChild();
            draw_footer(app, touch);
            igTextDisabled("%s", TR("Verde: mapeado. Amarelo: em dúvida. Vermelho: faltando. Clique num papel e depois no osso (na lista ou na vista 3D)."));
        } else {
            // a phone: everything in one column that scrolls
            if (igBeginChild_Str("##rwall", V2(0, 0), ImGuiChildFlags_None, 0)) {
                float w = igGetContentRegionAvail().x, half = (w - igGetStyle()->ItemSpacing.x) * 0.5f;
                for (int side = 0; side < 2; side++) {
                    igPushID_Int(side);
                    side_header(app, side, w);
                    igPopID();
                }
                for (int side = 0; side < 2; side++) {
                    if (side) igSameLine(0.0f, -1.0f);
                    igPushID_Int(side);
                    if (igBeginChild_Str("##sil", V2(half, half * 1.5f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) {
                        igTextDisabled("%s", side ? TR("Destino") : TR("Origem"));
                        draw_silhouette(app, side, igGetContentRegionAvail(), dot);
                    }
                    igEndChild();
                    igPopID();
                }
                draw_footer(app, touch);
                draw_role(app, touch);
                for (int side = 0; side < 2; side++) {
                    igSeparatorText(side ? TR("Mapa do destino") : TR("Mapa da origem"));
                    side_buttons(app, side, w, touch);
                }
                draw_options(app, touch);
            }
            igEndChild();
        }
    }
}
