// The correspondence screen of the character definition (plan item AM7; HumanIK's character definition is the model):
// a silhouette with a dot per role in the color of how sure the role is (green found, yellow in doubt, red a main
// role without a bone), the armature's bones beside it, and what the user does to the map: drag a bone onto a role,
// give the active bone to the selected role, clear a role, mirror one side to the other, put the rig in the T pose,
// save and load a .tlmap, and remember the map for rigs with the same bone names.
//
// One of the optional pose tools (rule 15.0 of the plan): opened from the Character definition panel, which only
// exists with the tools on. Every action is a function the in-app test calls (no system input).
#include <stdio.h>
#include <string.h>

#include "charmap.h"
#include "platform.h"
#include "pose_ref.h"
#include "skeleton_lib.h"
#include "ui.h"

static struct {
    bool open;
    int object;       // the armature object the screen works on
    int role;         // the selected role (CR_NONE: none)
    int silhouette;   // -1: by the class of the rig
    char filter[64];
    int draws;
    char remember_dir[1100]; // "": <settings folder>/charmaps
    int guide;        // the guide's step, -1: off
    int guide_seen;   // the active bone when the step began (a new active bone is the user's pick)
} s_scr = { .silhouette = -1, .guide = -1 };

void ui_charmap_screen_open(App* app, int object) {
    (void)app;
    s_scr.open = true;
    s_scr.object = object;
    s_scr.role = CR_NONE;
    s_scr.silhouette = -1;
}
void ui_charmap_screen_close(void) {
    s_scr.open = false;
    s_scr.guide = -1;
}
bool ui_charmap_screen_is_open(void) { return s_scr.open; }
int ui_charmap_screen_draw_count(void) { return s_scr.draws; }
void ui_charmap_screen_select_role(int role) { s_scr.role = role; }

// Where the remembered maps live. The in-app test points it at a folder of its own.
void ui_charmap_set_remember_dir(const char* dir) { snprintf(s_scr.remember_dir, sizeof s_scr.remember_dir, "%s", dir ? dir : ""); }
bool ui_charmap_remember_dir(char* out, size_t cap) {
    if (s_scr.remember_dir[0]) {
        snprintf(out, cap, "%s", s_scr.remember_dir);
        return true;
    }
    char base[1024];
    if (!tl_config_dir(base, sizeof base)) return false;
    snprintf(out, cap, "%s/charmaps", base);
    return true;
}

// --- What the screen's buttons do (each one undo step) -------------------------------------------------------------------------

// A bone given to a role (bone -1: the role is cleared).
bool ui_charmap_screen_assign(App* app, Armature* a, int role, int bone) {
    if (!a) return false;
    CharMap* m = armature_charmap_ensure(a);
    if (!m || !charmap_assign(m, a, role, bone)) return false;
    char label[64];
    charrole_label(role, label, sizeof label);
    undo_push(app, bone >= 0 ? N_("Escolher osso do papel") : N_("Limpar papel"));
    if (bone >= 0) app_set_status(app, "%s: %s", label, a->bones[bone].name);
    else app_set_status(app, TR("%s: sem osso"), label);
    return true;
}

// One side's roles mirrored to the other (1: left to right, 2: right to left). Returns how many roles changed.
int ui_charmap_screen_mirror(App* app, Armature* a, int from_side) {
    if (!a || !a->charmap) return 0;
    int n = charmap_mirror_side(a->charmap, a, from_side);
    if (n) undo_push(app, N_("Espelhar papéis"));
    app_set_status(app, TR("%d papéis espelhados para o outro lado"), n);
    return n;
}

bool ui_charmap_screen_save(App* app, Armature* a, const char* path) {
    char err[256] = "";
    if (!a || !a->charmap) return false;
    if (!charmap_save_file(a->charmap, path, err, sizeof err)) {
        app_set_status(app, "%s", err);
        return false;
    }
    app_set_status(app, TR("Mapa de personagem salvo em %s"), path);
    return true;
}

// The map is kept for rigs with the same bone names: Analyze Rig uses it from then on.
bool ui_charmap_screen_remember(App* app, Armature* a) {
    char dir[1100], err[256] = "";
    if (!a || !a->charmap || !ui_charmap_remember_dir(dir, sizeof dir)) return false;
    if (!charmap_remember_save(dir, a, a->charmap, err, sizeof err)) {
        app_set_status(app, "%s", err);
        return false;
    }
    app_set_status(app, "%s", TR("Mapa lembrado: rigs com os mesmos nomes de ossos já chegam com ele ao analisar"));
    return true;
}

bool ui_charmap_screen_forget(App* app, Armature* a) {
    char dir[1100];
    if (!a || !ui_charmap_remember_dir(dir, sizeof dir) || !charmap_remember_forget(dir, a)) return false;
    app_set_status(app, "%s", TR("Mapa lembrado apagado"));
    return true;
}

// The ready map of a known source skeleton (skeleton_lib.h) put on the armature: for a skeleton Analyze Rig did not
// recognize by itself (extra bones, other names for a few joints). Returns how many roles got a bone (0: nothing changed).
int ui_charmap_screen_apply_library(App* app, Armature* a, int skeleton) {
    static CharMap found;
    if (!a) return 0;
    // fewer than half of the joints that carry a role: this rig is not that skeleton, and the map it has stays
    int rf = 0, rt = 0;
    skellib_match(skeleton, a, &rf, &rt, NULL);
    int n = rf * 2 >= rt ? skellib_map(skeleton, a, &found) : 0;
    if (!n) {
        app_set_status(app, TR("Este rig não tem as juntas de %s"), TR(skellib_name(skeleton)));
        return 0;
    }
    CharMap* m = armature_charmap_ensure(a);
    if (!m) return 0;
    *m = found;
    undo_push(app, N_("Aplicar esqueleto conhecido"));
    app_set_status(app, TR("%s: %d papéis com osso"), TR(skellib_name(skeleton)), n);
    return n;
}

// --- The guide -------------------------------------------------------------------------------------------------------------------

void ui_charmap_screen_guide_start(App* app, int object) {
    ui_charmap_screen_open(app, object);
    s_scr.guide = 0;
    s_scr.role = CHARMAP_GUIDE_ROLES[0];
    Scene* s = &app->scene;
    const Armature* a = object >= 0 && object < s->object_count ? object_armature(s, &s->objects[object]) : NULL;
    s_scr.guide_seen = a ? a->active : -1;
    app_set_status(app, "%s", TR("Definir passo a passo: clique no osso pedido na vista 3D (Modo Pose) ou na lista"));
}

bool ui_charmap_screen_guide_active(void) { return s_scr.open && s_scr.guide >= 0; }
int ui_charmap_screen_guide_step(void) { return ui_charmap_screen_guide_active() ? s_scr.guide : -1; }

static void guide_next(App* app, Armature* a) {
    s_scr.guide++;
    s_scr.guide_seen = a->active;
    if (s_scr.guide < CHARMAP_GUIDE_COUNT) {
        s_scr.role = CHARMAP_GUIDE_ROLES[s_scr.guide];
        return;
    }
    // the last pick: the bones between them, the other side, then the analyzer for the rest (fingers, eyes, chains)
    s_scr.guide = -1;
    CharMap* m = armature_charmap_ensure(a);
    if (!m) return;
    int filled = charmap_fill_from_picks(m, a);
    static CharMap done;
    CharAnalysis rep;
    if (charmap_analyze(a, m, &done, &rep)) {
        CharMap before = *m;
        *m = done;
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) // the limits and masses the roles had
            if (m->roles[r].bone[0] && strcmp(m->roles[r].bone, before.roles[r].bone) == 0) {
                m->roles[r].has_limit = before.roles[r].has_limit;
                memcpy(m->roles[r].lim_min, before.roles[r].lim_min, sizeof m->roles[r].lim_min);
                memcpy(m->roles[r].lim_max, before.roles[r].lim_max, sizeof m->roles[r].lim_max);
                m->roles[r].mass = before.roles[r].mass;
                m->roles[r].mass_center = before.roles[r].mass_center;
            }
        m->mass_source = before.mass_source;
        charpose_update(a, m);
    }
    undo_push(app, N_("Definir personagem passo a passo"));
    int total = charmap_main_total();
    app_set_status(app, TR("Personagem definido: %d de %d papéis principais (%d completados pelo Tlender)"), total - charmap_missing_main(m, NULL, 0), total,
                   filled);
}

bool ui_charmap_screen_guide_pick(App* app, Armature* a, int bone) {
    if (!a || s_scr.guide < 0 || s_scr.guide >= CHARMAP_GUIDE_COUNT || bone < 0 || bone >= a->bone_count) return false;
    CharMap* m = armature_charmap_ensure(a);
    if (!m) return false;
    int role = CHARMAP_GUIDE_ROLES[s_scr.guide];
    if (s_scr.guide == 0) { // a new definition: the picks replace what the map had
        charmap_clear(m);
        s_scr.guide_seen = -1;
    }
    if (!charmap_assign(m, a, role, bone)) return false;
    guide_next(app, a);
    return true;
}

void ui_charmap_screen_guide_skip(App* app, Armature* a) {
    if (!a || s_scr.guide < 0) return;
    guide_next(app, a);
}

static void draw_guide(App* app, Armature* a) {
    int step = s_scr.guide;
    char label[64];
    charrole_label(CHARMAP_GUIDE_ROLES[step], label, sizeof label);
    igSeparatorText(TR("Definir passo a passo"));
    igText(TR("Passo %d de %d"), step + 1, CHARMAP_GUIDE_COUNT);
    igTextColored((ImVec4_c){ 0.45f, 0.85f, 1.0f, 1.0f }, TR("Clique no osso: %s"), label);
    igPushTextWrapPos(0.0f);
    igTextDisabled("%s", TR("Na vista 3D (Modo Pose) ou na lista de ossos. Os ossos entre os escolhidos, o outro lado e os dedos o Tlender completa."));
    igPopTextWrapPos();
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    if (igButton(TR("Pular este"), V2(bw, 0))) ui_charmap_screen_guide_skip(app, a);
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Cancelar guia"), V2(bw, 0))) s_scr.guide = -1;
    // a bone made active in the 3D view since the step began is the pick
    if (s_scr.guide >= 0 && a->active >= 0 && a->active != s_scr.guide_seen) ui_charmap_screen_guide_pick(app, a, a->active);
}

// --- Drawing -----------------------------------------------------------------------------------------------------------------------

static ImU32 role_color(const CharMap* m, int role) {
    switch (charmap_confidence_level(m, role)) {
    case 2: return COL32(90, 200, 110, 255);
    case 1: return COL32(235, 195, 70, 255);
    default: return charrole_main(role) ? COL32(225, 80, 80, 255) : COL32(110, 110, 118, 255);
    }
}

static void role_tooltip(const CharMap* m, int role) {
    char label[64];
    charrole_label(role, label, sizeof label);
    const CharRoleMap* rm = &m->roles[role];
    if (rm->bone[0]) igSetItemTooltip("%s\n%s  (%.0f%%, %s)", label, rm->bone, 100.0 * (double)rm->confidence, TR(charmap_source_name(rm->source)));
    else igSetItemTooltip("%s\n%s", label, charrole_main(role) ? TR("Sem osso (papel principal)") : TR("Sem osso"));
}

static void draw_silhouette(App* app, Armature* a, CharMap* m, ImVec2_c size) {
    int sil = s_scr.silhouette >= 0 ? s_scr.silhouette : charmap_silhouette_for(m);
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c o = igGetCursorScreenPos();
    float side = size.x < size.y ? size.x : size.y, sc = ui_s();
    float ox = o.x + (size.x - side) * 0.5f, oy = o.y;
    ImDrawList_AddRectFilled(dl, o, V2(o.x + size.x, o.y + size.y), theme_with_alpha(g_theme.text, 0.04f), 6.0f * sc, 0);
    // the body: a line from each role to the role above it
    for (int r = CR_HIPS; r < CR_COUNT; r++) {
        int p = charrole_parent(r);
        if (p == CR_NONE || p == CR_ROOT || charrole_is_twist(r) || r == CR_JAW || r == CR_EYE_L || r == CR_EYE_R) continue;
        float x0, y0, x1, y1;
        charmap_silhouette_place(sil, r, &x0, &y0);
        charmap_silhouette_place(sil, p, &x1, &y1);
        bool finger_root = charrole_is_finger(r) && !charrole_is_finger(p);
        if (finger_root) continue; // the hands are drawn apart from the body
        ImDrawList_AddLine(dl, V2(ox + x0 * side, oy + y0 * side), V2(ox + x1 * side, oy + y1 * side), theme_with_alpha(g_theme.text, 0.28f), 5.0f * sc);
    }
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        float x, y;
        charmap_silhouette_place(sil, r, &x, &y);
        bool small = charrole_is_finger(r) || charrole_is_twist(r) || r == CR_EYE_L || r == CR_EYE_R || r == CR_JAW;
        float rad = (small ? 5.0f : 8.0f) * sc;
        ImVec2_c c = V2(ox + x * side, oy + y * side);
        igSetCursorScreenPos(V2(c.x - rad - 2.0f, c.y - rad - 2.0f));
        igPushID_Int(r);
        bool click = igInvisibleButton("##role", V2(2.0f * rad + 4.0f, 2.0f * rad + 4.0f), 0);
        bool hot = igIsItemHovered(0);
        role_tooltip(m, r);
        if (click) s_scr.role = r;
        if (igBeginDragDropTarget()) {
            const ImGuiPayload* pl = igAcceptDragDropPayload("TL_BONE", 0);
            if (pl && pl->DataSize == (int)sizeof(int)) {
                int bone = *(const int*)pl->Data;
                s_scr.role = r;
                ui_charmap_screen_assign(app, a, r, bone);
                m = a->charmap;
            }
            igEndDragDropTarget();
        }
        igPopID();
        ImDrawList_AddCircleFilled(dl, c, rad, role_color(m, r), 16);
        if (r == s_scr.role) ImDrawList_AddCircle(dl, c, rad + 3.0f * sc, COL32(255, 255, 255, 235), 20, 2.0f * sc);
        else if (hot) ImDrawList_AddCircle(dl, c, rad + 2.0f * sc, theme_with_alpha(g_theme.text, 0.6f), 20, 1.0f * sc);
    }
    igSetCursorScreenPos(o);
    igDummy(size);
}

static void draw_side(App* app, int object, Armature* a, CharMap* m) {
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    igText(TR("Classe: %s"), TR(charmap_class_name(m->rig_class)));
    int total = charmap_main_total();
    igText(TR("Papéis principais: %d de %d"), total - charmap_missing_main(m, NULL, 0), total);
    static const char* const sil_names[CSIL_COUNT] = { N_("Pessoa"), N_("Quadrúpede") };
    int sil = s_scr.silhouette >= 0 ? s_scr.silhouette : charmap_silhouette_for(m);
    ui_prop_label(TR("Silhueta"));
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##sil", TR(sil_names[sil]), 0)) {
        for (int i = 0; i < CSIL_COUNT; i++)
            if (igSelectable_Bool(TR(sil_names[i]), i == sil, 0, V2(0, 0))) s_scr.silhouette = i;
        igEndCombo();
    }
    if (s_scr.guide >= 0) {
        draw_guide(app, a);
        m = a->charmap;
    } else {
        if (igButton(TR("Definir passo a passo"), V2(-1.0f, 0))) ui_charmap_screen_guide_start(app, object);
        igSetItemTooltip("%s", TR("Para um rig que o Tlender não reconheceu: você clica em 7 ossos (quadril, peito, cabeça, braço, mão, coxa e pé "
                                  "de um lado) e o resto é completado sozinho."));
    }
    igSeparatorText(TR("Papel selecionado"));
    if (s_scr.role > CR_NONE && s_scr.role < CR_COUNT) {
        char label[64];
        charrole_label(s_scr.role, label, sizeof label);
        const CharRoleMap* rm = &m->roles[s_scr.role];
        igText("%s", label);
        if (rm->bone[0]) igTextDisabled("%s  (%.0f%%, %s)", rm->bone, 100.0 * (double)rm->confidence, TR(charmap_source_name(rm->source)));
        else igTextDisabled("%s", TR("Sem osso"));
        bool has_active = a->active >= 0 && a->active < a->bone_count;
        igBeginDisabled(!has_active);
        if (igButton(TR("Usar osso ativo"), V2(bw, 0))) ui_charmap_screen_assign(app, a, s_scr.role, a->active);
        igEndDisabled();
        igSetItemTooltip("%s", TR("Dá ao papel selecionado o osso ativo da armature (o que está selecionado na vista 3D ou na lista abaixo)."));
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Limpar papel"), V2(bw, 0))) ui_charmap_screen_assign(app, a, s_scr.role, -1);
    } else {
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Clique num papel da silhueta, ou arraste um osso da lista para cima dele."));
        igPopTextWrapPos();
    }
    m = a->charmap;
    igSeparatorText(TR("Ossos"));
    igSetNextItemWidth(-1.0f);
    igInputTextWithHint("##bonefilter", TR("Buscar"), s_scr.filter, sizeof s_scr.filter, 0, NULL, NULL);
    float list_h = igGetContentRegionAvail().y - igGetFrameHeightWithSpacing() * 6.2f;
    if (list_h < 120.0f * ui_s()) list_h = 120.0f * ui_s();
    if (igBeginChild_Str("##bones", V2(0, list_h), ImGuiChildFlags_Borders, 0)) {
        for (int b = 0; b < a->bone_count; b++) {
            const char* name = a->bones[b].name;
            if (s_scr.filter[0]) {
                // case-insensitive "contains"
                bool hit = false;
                size_t fl = strlen(s_scr.filter);
                for (const char* p = name; *p && !hit; p++) {
                    size_t k = 0;
                    while (k < fl && p[k] && ((p[k] | 32) == (s_scr.filter[k] | 32))) k++;
                    hit = k == fl;
                }
                if (!hit) continue;
            }
            int role = charmap_role_of_bone(m, name);
            char row[160];
            if (role != CR_NONE) {
                char label[64];
                charrole_label(role, label, sizeof label);
                snprintf(row, sizeof row, "%s    [%s]", name, label);
            } else snprintf(row, sizeof row, "%s", name);
            igPushID_Int(b);
            if (role == CR_NONE) igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
            bool click = igSelectable_Bool(row, b == a->active, ImGuiSelectableFlags_AllowDoubleClick, V2(0, 0));
            if (role == CR_NONE) igPopStyleColor(1);
            if (click && s_scr.guide >= 0) {
                a->active = b;
                ui_charmap_screen_guide_pick(app, a, b);
                m = a->charmap;
            } else if (click) {
                a->active = b;
                if (role != CR_NONE) s_scr.role = role;
                if (igIsMouseDoubleClicked_Nil(0) && s_scr.role != CR_NONE) ui_charmap_screen_assign(app, a, s_scr.role, b);
            }
            if (igBeginDragDropSource(0)) {
                igSetDragDropPayload("TL_BONE", &b, sizeof b, ImGuiCond_Once);
                igTextUnformatted(name, NULL);
                igEndDragDropSource();
            }
            igPopID();
        }
    }
    igEndChild();
    m = a->charmap;
    if (igButton(TR("Analisar rig"), V2(bw, 0))) ui_charmap_analyze(app, a, NULL);
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Pôr em T-pose"), V2(bw, 0))) ui_charmap_pose(app, a, 0.0f);
    if (igButton(TR("Espelhar E > D"), V2(bw, 0))) ui_charmap_screen_mirror(app, a, 1);
    igSetItemTooltip("%s", TR("Cada papel do lado esquerdo dá ao lado direito o osso espelhado (pelo nome do osso, ou pelo lugar dele)."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Espelhar D > E"), V2(bw, 0))) ui_charmap_screen_mirror(app, a, 2);
    if (igButton(TR("Salvar mapa (.tlmap)..."), V2(bw, 0))) {
        char path[TL_PATH_MAX] = "";
        if (platform_file_dialog_ext(app->window, true, TR("Mapa de personagem"), "tlmap", path, sizeof path)) ui_charmap_screen_save(app, a, path);
    }
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Carregar mapa (.tlmap)..."), V2(bw, 0))) {
        char path[TL_PATH_MAX] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Mapa de personagem"), "tlmap", path, sizeof path)) {
            static CharMap loaded;
            char err[256] = "";
            if (charmap_load_file(&loaded, path, err, sizeof err)) {
                int dropped = charmap_validate(&loaded, a);
                *a->charmap = loaded;
                charpose_update(a, a->charmap);
                undo_push(app, N_("Carregar mapa de personagem"));
                app_set_status(app, TR("Mapa carregado: %d papéis (%d sem osso neste rig)"), charmap_mapped_count(a->charmap), dropped);
            } else app_set_status(app, "%s", err);
        }
    }
    if (igButton(TR("Lembrar para rigs com os mesmos nomes"), V2(-1.0f, 0))) ui_charmap_screen_remember(app, a);
    igSetItemTooltip("%s", TR("Guarda este mapa na pasta de configurações. Um rig com os mesmos nomes de ossos já recebe este mapa quando for "
                              "analisado, em qualquer projeto."));
    static int known = 0;
    ui_prop_label(TR("Esqueleto conhecido"));
    float aw = igCalcTextSize(TR("Aplicar"), NULL, false, -1.0f).x + 16.0f * ui_s();
    igSetNextItemWidth(igGetContentRegionAvail().x - aw - igGetStyle()->ItemSpacing.x);
    if (igBeginCombo("##known", TR(skellib_name(known)), 0)) {
        for (int i = 0; i < SKL_COUNT; i++) {
            if (igSelectable_Bool(TR(skellib_name(i)), i == known, 0, V2(0, 0))) known = i;
            igSetItemTooltip("%s", TR(skellib_note(i)));
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Os esqueletos em que o movimento costuma vir. Aplicar dá a este rig o mapa pronto do esqueleto escolhido, pelos nomes "
                              "das juntas. Analisar rig já faz isso sozinho quando reconhece o esqueleto."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Aplicar"), V2(aw, 0))) ui_charmap_screen_apply_library(app, a, known);
    if (igButton(TR("Prévia com movimento de teste"), V2(-1.0f, 0))) ui_retarget_test_motion(app, object);
    igSetItemTooltip("%s", TR("Põe ao lado um boneco que dá um passo no lugar e mostra este personagem copiando o movimento, para conferir o mapa. Toque a "
                              "animação para ver. O boneco é um objeto comum (apague quando quiser) e a prévia se desliga no painel Retarget."));
}

void ui_charmap_screen_draw(App* app) {
    if (!s_scr.open) return;
    Scene* s = &app->scene;
    Armature* a = posemotion_enabled() && s_scr.object >= 0 && s_scr.object < s->object_count ? object_armature(s, &s->objects[s_scr.object]) : NULL;
    if (!a) { // the tools were switched off, the object is gone or is no longer an armature
        s_scr.open = false;
        return;
    }
    float sc = ui_s();
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowSize(V2(920 * sc, 640 * sc), ImGuiCond_FirstUseEver);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_FirstUseEver, V2(0.5f, 0.5f));
    bool open = true;
    char title[160];
    snprintf(title, sizeof title, "%s: %s###charmapscreen", TR("Correspondência de ossos"), s->objects[s_scr.object].name);
    if (igBegin(title, &open, ImGuiWindowFlags_NoCollapse)) {
        s_scr.draws++;
        CharMap* m = armature_charmap_ensure(a);
        if (m) {
            ImVec2_c avail = igGetContentRegionAvail();
            float left = avail.x * 0.56f;
            if (igBeginChild_Str("##sil", V2(left, avail.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) {
                ImVec2_c inner = igGetContentRegionAvail();
                draw_silhouette(app, a, m, V2(inner.x, inner.y - igGetTextLineHeightWithSpacing()));
                igTextDisabled("%s", TR("Verde: certo. Amarelo: em dúvida. Vermelho: papel principal sem osso."));
            }
            igEndChild();
            igSameLine(0.0f, -1.0f);
            if (igBeginChild_Str("##side", V2(0, avail.y), ImGuiChildFlags_None, 0)) draw_side(app, s_scr.object, a, a->charmap);
            igEndChild();
        }
    }
    igEnd();
    if (!open) s_scr.open = false;
}
