// The Pose Library editor (ED_POSELIB, sugestão #102): the stored poses (pose actions, Action.is_pose) as square
// previews seen through the scene camera (app_animtl.c's background renders), in a window of its own next to the
// Animation workspace's editors. It shows every pose of the file or only the selected character's (the armature it was
// stored from, or a pose that names its bones), filtered by who made it for the pipeline (Animation: a shot's pose by
// the animator; Rigging: a pose of the character, shipped with the rig) and by name, and applies with a blend, flipped,
// and on the selected bones only. The character picker keeps its smaller library (ui_rig.c).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "app_animtl.h"
#include "app_assets.h"
#include "ui.h"

static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;

enum { PL_SHOW_ALL = 0, PL_SHOW_SELECTED = 1 };

typedef struct PoseLibState {
    int area;          // ui_current_area() + 1 (0: free)
    int show;          // PL_SHOW_*
    int role_filter;   // -1 every role, else PoseRole
    char search[64];
    char new_name[TL_ACTION_NAME_LEN];
    int new_role;      // PoseRole of the next stored pose
    float blend;
    bool flipped;
    bool only_selected;
    float cell;        // preview size (unscaled px)
    int rename;        // the action being renamed (-1)
    bool rename_open;  // its popup opens on the next frame
    char rename_buf[TL_ACTION_NAME_LEN];
} PoseLibState;

static PoseLibState s_states[16];

static PoseLibState* pl_state(int area) {
    for (int i = 0; i < 16; i++)
        if (s_states[i].area == area + 1) return &s_states[i];
    for (int i = 0; i < 16; i++)
        if (!s_states[i].area) {
            PoseLibState* p = &s_states[i];
            memset(p, 0, sizeof *p);
            p->area = area + 1;
            p->role_filter = -1;
            p->blend = 1.0f;
            p->only_selected = true;
            p->cell = 104.0f;
            p->rename = -1;
            snprintf(p->new_name, sizeof p->new_name, "Pose");
            return p;
        }
    return &s_states[15];
}

// The character the library works on: the armature in Pose Mode, else the active armature or the one deforming the
// active mesh (-1: none).
static int pl_character(const App* app) {
    const Scene* s = &app->scene;
    if (app->mode == MODE_POSE && app->edit_object >= 0) return app->edit_object;
    if (s->active < 0 || s->active >= s->object_count) return -1;
    const Object* o = &s->objects[s->active];
    if (o->type == OBJ_ARMATURE) return s->active;
    if (o->type == OBJ_MESH) return object_deform_armature(s, o);
    return -1;
}

bool poselib_pose_fits(const Scene* s, const Action* act, int character) {
    if (character < 0 || character >= s->object_count) return false;
    const Object* o = &s->objects[character];
    if (act->pose_owner[0]) return strcmp(act->pose_owner, o->name) == 0;
    // a pose from before the owner was kept: the character's when most of the bones it names are this armature's
    if (o->type != OBJ_ARMATURE || o->armature < 0) return false;
    const Armature* a = &s->armatures[o->armature];
    int named = 0, found = 0;
    for (int c = 0; c < act->curve_count; c++) {
        const char* b = act->curves[c].bone;
        if (!b[0]) continue;
        named++;
        found += armature_find_bone(a, b) >= 0;
    }
    return named > 0 && found * 2 >= named;
}

static bool name_matches(const char* name, const char* search) {
    if (!search[0]) return true;
    size_t n = strlen(search);
    for (const char* p = name; *p; p++) {
        size_t k = 0;
        while (k < n && p[k]) {
            char a = p[k], b = search[k];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            k++;
        }
        if (k == n) return true;
    }
    return false;
}

static ImU32 role_color(int role) {
    return role == POSE_ROLE_RIGGING ? COL32(232, 150, 60, 255) : COL32(80, 150, 235, 255);
}

static const char* role_name(int role) { return role == POSE_ROLE_RIGGING ? TR("Rigging") : TR("Animação"); }

// Selects the bones the pose has curves for (Pose Mode).
static void select_pose_bones(App* app, const Action* act) {
    Armature* a = app_pose_armature(app);
    if (!a) return;
    armature_select_all(a, 1, false);
    int n = 0;
    for (int c = 0; c < act->curve_count; c++) {
        int b = armature_find_bone(a, act->curves[c].bone);
        if (b < 0 || a->bones[b].select) continue;
        a->bones[b].select = true;
        if (a->active < 0 || !a->bones[a->active].select) a->active = b;
        n++;
    }
    undo_push(app, N_("Selecionar os ossos da pose"));
    app_set_status(app, TR("%d osso(s) da pose selecionados"), n);
}

// The next control on the same row when its w pixels fit, else at the start of the next row (narrow areas wrap).
static void pl_flow(float w, float gap) {
    igSameLine(0, gap);
    if (igGetContentRegionAvail().x < w) igNewLine();
}

static float pl_check_w(const char* label) {
    return igGetFrameHeight() + igGetStyle()->ItemInnerSpacing.x + igCalcTextSize(label, NULL, true, -1).x;
}

static void pl_toolbar(App* app, PoseLibState* ps, int character) {
    float sc = app->ui_scale, g = 4 * sc;
    // what shows
    const char* shows[2] = { TR("Todas do arquivo"), TR("Do selecionado") };
    igSetNextItemWidth(140 * sc);
    igCombo_Str_arr("##plshow", &ps->show, shows, 2, -1);
    ui_tooltip(TR("Todas as poses guardadas no arquivo, ou só as do personagem selecionado"), -1);
    pl_flow(130 * sc, g);
    const char* roles[3] = { TR("Todas as origens"), TR("Animação"), TR("Rigging") };
    int rf = ps->role_filter + 1;
    igSetNextItemWidth(130 * sc);
    if (igCombo_Str_arr("##plrole", &rf, roles, 3, -1)) ps->role_filter = rf - 1;
    ui_tooltip(TR("Quem fez a pose: Animação (pose de um plano) ou Rigging (pose do personagem, entregue com o rig)"), -1);
    pl_flow(120 * sc, g);
    igSetNextItemWidth(fmaxf(120 * sc, fminf(260 * sc, igGetContentRegionAvail().x - 104 * sc)));
    igInputTextWithHint("##plsearch", TR("Buscar pelo nome"), ps->search, sizeof ps->search, 0, NULL, NULL);
    pl_flow(100 * sc, g);
    igSetNextItemWidth(100 * sc);
    ui_slider_float("##plcell", &ps->cell, 64.0f, 220.0f, TR("Tamanho %.0f"));

    // storing
    igSetNextItemWidth(130 * sc);
    igInputText("##plname", ps->new_name, sizeof ps->new_name, 0, NULL, NULL);
    pl_flow(100 * sc, g);
    const char* nroles[2] = { TR("Animação"), TR("Rigging") };
    igSetNextItemWidth(100 * sc);
    igCombo_Str_arr("##plnrole", &ps->new_role, nroles, 2, -1);
    ui_tooltip(TR("A origem da pose que vai ser guardada"), -1);
    pl_flow(igCalcTextSize(TR("Guardar pose"), NULL, false, -1).x + 40 * sc, g);
    igBeginDisabled(app->mode != MODE_POSE);
    if (ui_button(TR("Guardar pose"), ICON_ADD, 0)) app_pose_library_add_ex(app, ps->new_name, ps->new_role);
    ui_tooltip(TR("Guarda a pose dos ossos selecionados (todos, se nenhum) no personagem em Modo Pose"), -1);
    pl_flow(igGetFrameHeight() * 2 + g, g);
    if (ui_icon_button("##plasset", ICON_AS_BROWSER, false, TR("Guardar a pose como asset (Navegador de assets)")))
        app_assets_mark_pose(app);
    igEndDisabled();
    igSameLine(0, g);
    if (ui_icon_button("##plrefresh", ICON_REFRESH, false, TR("Atualizar as miniaturas das poses mostradas (pela câmera da cena)"))) {
        const Scene* s = &app->scene;
        for (int i = 0; i < s->action_cap; i++)
            if (s->actions[i].used && s->actions[i].is_pose &&
                (ps->show == PL_SHOW_ALL || poselib_pose_fits(s, &s->actions[i], character)))
                app_pose_thumb_refresh(app, i);
    }

    // applying
    igSetNextItemWidth(120 * sc);
    ui_slider_float("##plblend", &ps->blend, 0.0f, 1.0f, TR("Mistura %.2f"));
    pl_flow(pl_check_w(TR("Espelhada")), 6 * sc);
    igCheckbox(TR("Espelhada"), &ps->flipped);
    pl_flow(pl_check_w(TR("Só ossos selecionados")), 6 * sc);
    igCheckbox(TR("Só ossos selecionados"), &ps->only_selected);
    ui_tooltip(TR("Com ossos selecionados, só eles recebem a pose; desligado, todos os ossos da pose"), -1);
}

void ui_draw_pose_library(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (!ui_area_begin(TR("Biblioteca de poses"), "poselib", x, y, w, h, AREA_WINDOW | ImGuiWindowFlags_NoScrollbar)) {
        ui_area_end();
        return;
    }
    PoseLibState* ps = pl_state(ui_current_area());
    ui_area_header(app, TR("Biblioteca de poses"));
    int character = pl_character(app);
    pl_toolbar(app, ps, character);
    if (ps->show == PL_SHOW_SELECTED && character < 0) {
        igTextDisabled(TR("Selecione um personagem (a armature, ou a malha deformada por ela)."));
        ui_area_end();
        return;
    }

    igBeginChild_Str("##plgrid", V2(0, 0), ImGuiChildFlags_None, 0);
    float avail = igGetContentRegionAvail().x, gap = 8.0f * sc, cell = ps->cell * sc;
    int cols = (int)((avail + gap) / (cell + gap));
    if (cols < 1) cols = 1;
    int col = 0, shown = 0, total = 0;
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c mouse = igGetIO_Nil()->MousePos;
    for (int i = 0; i < s->action_cap; i++) {
        Action* act = &s->actions[i];
        if (!act->used || !act->is_pose) continue;
        total++;
        if (ps->show == PL_SHOW_SELECTED && !poselib_pose_fits(s, act, character)) continue;
        if (ps->role_filter >= 0 && act->pose_role != ps->role_filter) continue;
        if (!name_matches(act->name, ps->search)) continue;
        shown++;
        igPushID_Int(i);
        if (col) igSameLine(0, gap);
        igBeginGroup();
        ImVec2_c p = igGetCursorScreenPos();
        igInvisibleButton("##pose", V2(cell, cell), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        bool hov = igIsItemHovered(0);
        ImVec2_c q = V2(p.x + cell, p.y + cell);
        VkDescriptorSet set = app_pose_thumb_texture(app, i);
        ImDrawList_AddRectFilled(dl, p, q, g_theme.widget, 4 * sc, 0);
        if (set) {
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            ImDrawList_AddImageRounded(dl, ref, p, q, V2(0, 0), V2(1, 1), COL32(255, 255, 255, 255), 4 * sc, 0);
        } else {
            icon_draw_centered(dl, ICON_POSE, p.x, p.y, q.x, q.y, cell * 0.35f, theme_with_alpha(g_theme.icon, 0.5f));
        }
        if (app_pose_thumb_busy(app, i)) { // being rendered: a bar along the bottom
            float t = app_pose_thumb_progress(app, i);
            ImDrawList_AddRectFilled(dl, V2(p.x, q.y - 4 * sc), q, COL32(0, 0, 0, 120), 0, 0);
            ImDrawList_AddRectFilled(dl, V2(p.x, q.y - 4 * sc), V2(p.x + cell * t, q.y), g_theme.sel, 0, 0);
        }
        // the origin as a colored corner tab (blue: Animation, orange: Rigging)
        float tab = fmaxf(10.0f * sc, cell * 0.12f);
        ImDrawList_AddTriangleFilled(dl, p, V2(p.x + tab, p.y), V2(p.x, p.y + tab), role_color(act->pose_role));
        ImDrawList_AddRect(dl, p, q, hov ? g_theme.sel : theme_with_alpha(g_theme.text_dim, 0.3f), 4 * sc, hov ? 2.0f : 1.0f, 0);
        // the refresh arrow in the top-right corner
        float bs = fmaxf(18.0f * sc, cell * 0.2f);
        ImVec2_c b0 = V2(q.x - bs - 3 * sc, p.y + 3 * sc), b1 = V2(q.x - 3 * sc, p.y + 3 * sc + bs);
        bool on_refresh = hov && mouse.x >= b0.x && mouse.x <= b1.x && mouse.y >= b0.y && mouse.y <= b1.y;
        if (hov || !set) {
            ImDrawList_AddRectFilled(dl, b0, b1, on_refresh ? g_theme.sel : COL32(0, 0, 0, 140), 3 * sc, 0);
            icon_draw_centered(dl, ICON_REFRESH, b0.x, b0.y, b1.x, b1.y, bs * 0.75f, COL32(255, 255, 255, 230));
        }
        if (igIsItemClicked(ImGuiMouseButton_Left)) {
            if (on_refresh) app_pose_thumb_refresh(app, i);
            else if (app->mode == MODE_POSE) app_pose_library_apply_ex(app, i, ps->blend, ps->flipped, ps->only_selected);
            else app_set_status(app, "%s", TR("Entre no Modo Pose para aplicar a pose"));
        }
        if (igIsItemClicked(ImGuiMouseButton_Right)) igOpenPopup_Str("##plmenu", 0);
        if (hov) {
            char tip[256];
            snprintf(tip, sizeof tip, "%s\n%s: %s%s%s", act->name, TR("Origem"), role_name(act->pose_role),
                     act->pose_owner[0] ? "\n" : "", act->pose_owner[0] ? act->pose_owner : "");
            ui_tooltip(on_refresh ? TR("Atualizar a miniatura (pela câmera da cena)") : tip, -1);
        }
        // the name under the preview
        char name[TL_ACTION_NAME_LEN];
        snprintf(name, sizeof name, "%s", act->name);
        while (strlen(name) > 1 && igCalcTextSize(name, NULL, false, -1).x > cell) name[strlen(name) - 1] = '\0';
        igTextUnformatted(name, NULL);
        igEndGroup();
        if (igBeginPopup("##plmenu", 0)) {
            igBeginDisabled(app->mode != MODE_POSE);
            if (ui_menu_item(ICON_POSE, TR("Aplicar"), -1, false, true)) app_pose_library_apply_ex(app, i, ps->blend, false, ps->only_selected);
            if (ui_menu_item(ICON_AN_POSE_MIRROR, TR("Aplicar espelhada"), -1, false, true))
                app_pose_library_apply_ex(app, i, ps->blend, true, ps->only_selected);
            if (ui_menu_item(ICON_NONE, TR("Selecionar os ossos da pose"), -1, false, true)) select_pose_bones(app, act);
            igEndDisabled();
            igSeparator();
            if (ui_menu_item(ICON_NONE, TR("Renomear"), -1, false, true)) {
                ps->rename = i;
                ps->rename_open = true;
                snprintf(ps->rename_buf, sizeof ps->rename_buf, "%s", act->name);
            }
            int other = act->pose_role == POSE_ROLE_RIGGING ? POSE_ROLE_ANIMATION : POSE_ROLE_RIGGING;
            char lbl[96];
            snprintf(lbl, sizeof lbl, TR("Marcar como %s"), role_name(other));
            if (ui_menu_item(ICON_NONE, lbl, -1, false, true)) {
                act->pose_role = other;
                undo_push(app, N_("Origem da pose"));
            }
            if (character >= 0 && strcmp(act->pose_owner, s->objects[character].name) != 0 &&
                ui_menu_item(ICON_NONE, TR("Ligar ao personagem selecionado"), -1, false, true)) {
                snprintf(act->pose_owner, sizeof act->pose_owner, "%s", s->objects[character].name);
                undo_push(app, N_("Personagem da pose"));
            }
            if (ui_menu_item(ICON_REFRESH, TR("Atualizar a miniatura"), -1, false, true)) app_pose_thumb_refresh(app, i);
            igSeparator();
            if (ui_menu_item(ICON_TRASH, TR("Excluir pose"), -1, false, true)) {
                scene_remove_action(s, i);
                undo_push(app, N_("Excluir pose"));
            }
            igEndPopup();
        }
        igPopID();
        col = (col + 1) % cols;
    }
    if (!shown)
        igTextDisabled(total ? TR("Nenhuma pose com estes filtros.")
                             : TR("Nenhuma pose guardada: no Modo Pose, selecione os ossos e clique em Guardar pose."));
    igEndChild();

    // renaming (a small modal over the grid)
    if (ps->rename_open) igOpenPopup_Str("##plrename", 0);
    ps->rename_open = false;
    if (igBeginPopup("##plrename", 0)) {
        igSetNextItemWidth(200 * sc);
        if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
        bool enter = igInputText("##plrn", ps->rename_buf, sizeof ps->rename_buf, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
        igSameLine(0, 4 * sc);
        if ((enter || ui_button(TR("OK"), ICON_NONE, 0)) && scene_action_c(s, ps->rename) && ps->rename_buf[0]) {
            scene_rename_action(s, ps->rename, ps->rename_buf);
            undo_push(app, N_("Renomear pose"));
            ps->rename = -1;
            igCloseCurrentPopup();
        }
        igEndPopup();
    } else {
        ps->rename = -1;
    }
    ui_area_end();
}
