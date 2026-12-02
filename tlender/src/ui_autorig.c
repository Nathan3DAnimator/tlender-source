// Auto-rig UI (autorig.h, app_autorig.c): the meta-rigs of Add > Armature, the Bone tab's Rig Module panel, the
// armature Data tab's Generate panel, the module chains and warnings drawn over a meta-rig in Edit Mode, the
// sidebar's Rig tools for the animator (IK/FK and snapping, spaces, curls, foot roll, selection, collections) and the
// Armature / Pose menu items.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "autorig.h"
#include "mech_rig.h"
#include "picker.h"
#include "ui.h"

// ---------------------------------------------------------------------------
// Add menu
// ---------------------------------------------------------------------------

void ui_add_armature_menu(App* app) {
    if (ui_menu_item(ICON_BONE, TR("Osso único"), -1, false, true)) app_add_armature(app);
    igSeparatorText(TR("Meta-rigs (auto-rig)"));
    for (int p = 0; p < METARIG_COUNT; p++) {
        igPushID_Int(p);
        if (ui_menu_item(ICON_ARMATURE, TR(metarig_preset_name(p)), -1, false, true)) app_add_metarig(app, p);
        igPopID();
    }
    igSeparatorText(TR("Mecânico"));
    for (int p = 0; p < MECH_COUNT; p++) {
        igPushID_Int(100 + p);
        if (ui_menu_item(ICON_ARMATURE, TR(mech_preset_name(p)), -1, false, true)) app_add_mech_rig(app, p);
        igSetItemTooltip("%s", TR(mech_preset_description(p)));
        igPopID();
    }
}

void ui_add_armature_search(App* app, UiSearch* sr) {
    char text[128];
    for (int p = 0; p < METARIG_COUNT; p++) {
        snprintf(text, sizeof text, "%s %s %s", TR(metarig_preset_name(p)), TR("Meta-rig"), TR("Armature"));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, ICON_ARMATURE, TR(metarig_preset_name(p)), TR("Meta-rig"))) {
            app_add_metarig(app, p);
            igCloseCurrentPopup();
        }
    }
    for (int p = 0; p < MECH_COUNT; p++) {
        snprintf(text, sizeof text, "%s %s %s %s", TR(mech_preset_name(p)), TR("Mecânico"), TR("Armature"), TR("Rig"));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, ICON_ARMATURE, TR(mech_preset_name(p)), TR("Mecânico"))) {
            app_add_mech_rig(app, p);
            igCloseCurrentPopup();
        }
    }
}

// ---------------------------------------------------------------------------
// Bone tab: Rig Module
// ---------------------------------------------------------------------------

static ImU32 module_color(int type, float alpha) {
    static const uint8_t c[RMOD_COUNT][3] = { { 160, 160, 160 }, { 235, 195, 60 }, { 235, 145, 60 }, { 80, 160, 245 },
                                              { 90, 205, 120 },  { 200, 125, 235 }, { 240, 110, 160 }, { 185, 185, 185 },
                                              { 120, 220, 230 }, { 230, 120, 90 },  { 245, 95, 120 },  { 140, 200, 255 },
                                              { 210, 180, 120 }, { 245, 160, 140 }, { 225, 200, 90 },  { 250, 120, 190 } };
    int t = type >= 0 && type < RMOD_COUNT ? type : 0;
    return COL32(c[t][0], c[t][1], c[t][2], (int)(alpha * 255.0f));
}

static bool flag_check(const char* label, RigModule* m, int flag) {
    bool on = (m->flags & flag) != 0;
    if (!ui_prop_check(label, &on)) return false;
    m->flags = (uint16_t)(on ? m->flags | flag : m->flags & ~flag);
    return true;
}

static bool segments_field(RigModule* m, const char* label) {
    int seg = m->segments;
    ui_next_limits(UI_HARD_RANGE); // the B-Bone's arrays
    if (!ui_prop_int(label, &seg, 0.1f, 2, TL_BBONE_MAX_SEGMENTS, "%d")) return false;
    m->segments = (uint8_t)(seg < 2 ? 2 : seg > TL_BBONE_MAX_SEGMENTS ? TL_BBONE_MAX_SEGMENTS : seg);
    return true;
}

// The module that covers a bone of the meta-rig (its own, or the one whose chain it is in), -1.
static int covering_module(const Armature* a, int bone) {
    for (int b = 0; b < a->bone_count; b++) {
        if (!a->bones[b].rigmod.type) continue;
        int chain[TL_RIG_CHAIN];
        int n = autorig_module_chain(a, b, chain, TL_RIG_CHAIN);
        for (int k = 0; k < n; k++)
            if (chain[k] == bone) return b;
        int ex[64];
        int ne = autorig_module_extra(a, b, ex, 64);
        for (int k = 0; k < ne; k++)
            if (ex[k] == bone) return b;
    }
    return -1;
}

static void issue_text(const AutorigIssue* is) {
    igPushStyleColor_Vec4(ImGuiCol_Text, is->level == AUTORIG_ISSUE_ERROR ? V4(1.0f, 0.42f, 0.38f, 1.0f) : V4(1.0f, 0.72f, 0.3f, 1.0f));
    igTextWrapped("%s", is->text);
    igPopStyleColor(1);
}

void ui_autorig_bone_panel(App* app, Armature* a, int bone, bool edit) {
    (void)edit;
    Bone* b = &a->bones[bone];
    if (a->autorig_rig) { // a generated bone: what it is
        if (!b->rig_role) return;
        igSeparatorText(TR("Rig gerado"));
        static const char* roles[4] = { "", N_("Controle"), N_("Deformação (DEF)"), N_("Mecanismo (MCH)") };
        RigModuleInfo mods[128];
        int n = autorig_modules(a, mods, 128);
        const char* mname = "";
        for (int i = 0; i < n; i++)
            if (mods[i].id == b->rig_module) mname = mods[i].name;
        igTextDisabled("%s%s%s", TR(roles[b->rig_role < 4 ? b->rig_role : 0]), mname[0] ? " · " : "", mname);
        igTextDisabled("%s", TR("Mudanças vão no meta-rig: Gerar rig refaz este rig mantendo pose, keys e pesos."));
        return;
    }
    if (!ui_panel_begin("rigmodule", TR("Módulo do rig"), true, NULL)) {
        ui_panel_end();
        return;
    }
    RigModule* m = &b->rigmod;
    int cover = covering_module(a, bone);
    if (!m->type && cover >= 0 && cover != bone)
        igTextDisabled(TR("Parte do módulo %s de %s"), TR(rig_module_type_name(a->bones[cover].rigmod.type)), a->bones[cover].name);
    const char* types[RMOD_COUNT];
    for (int t = 0; t < RMOD_COUNT; t++) types[t] = TR(rig_module_type_name(t));
    int type = m->type;
    if (ui_prop_combo(TR("Tipo"), &type, types, RMOD_COUNT)) {
        rig_module_defaults(m, type);
        a->revision++;
        undo_push(app, N_("Tipo do módulo"));
    }
    ui_tooltip(TR("O módulo cobre este osso e a cadeia de filhos conectados; ossos sem módulo viram controles simples"), -1);
    bool changed = false;
    int chain[TL_RIG_CHAIN];
    int n = m->type ? autorig_module_chain(a, bone, chain, TL_RIG_CHAIN) : 0;
    switch (m->type) {
    case RMOD_SPINE: {
        int pivot = m->pivot;
        ui_next_limits(UI_HARD_RANGE); // a bone of the chain
        if (ui_prop_int(TR("Pivô do torso"), &pivot, 0.05f, 1, n > 1 ? n - 1 : 1, "%d")) {
            m->pivot = (uint8_t)pivot;
            changed = true;
        }
        ui_tooltip(TR("A junta da coluna onde ficam o torso, o quadril e o peito"), -1);
        changed |= flag_check(TR("Controles FK"), m, RMF_FK);
        changed |= flag_check(TR("B-Bones"), m, RMF_BBONES);
        if (m->flags & RMF_BBONES) changed |= segments_field(m, TR("Segmentos"));
        break;
    }
    case RMOD_NECK:
        changed |= flag_check(TR("Isolar rotação da cabeça"), m, RMF_ISOLATE);
        changed |= flag_check(TR("B-Bones"), m, RMF_BBONES);
        if (m->flags & RMF_BBONES) changed |= segments_field(m, TR("Segmentos"));
        break;
    case RMOD_ARM:
    case RMOD_LEG: {
        const char* twists[RTWIST_COUNT];
        for (int t = 0; t < RTWIST_COUNT; t++) twists[t] = TR(rig_twist_name(t));
        int tw = m->twist;
        if (ui_prop_combo(TR("Torção"), &tw, twists, RTWIST_COUNT)) {
            m->twist = (uint8_t)tw;
            changed = true;
        }
        ui_tooltip(TR("B-Bones: os ossos DEF curvam e torcem com a mão / o pé. Ossos de torção: cada osso vira vários, "
                      "cada um com parte da torção do seguinte"),
                   -1);
        if (m->twist != RTWIST_NONE) changed |= segments_field(m, m->twist == RTWIST_BBONE ? TR("Segmentos") : TR("Ossos de torção"));
        changed |= flag_check(TR("IK elástico"), m, RMF_STRETCH);
        if (m->flags & RMF_STRETCH) {
            changed |= ui_prop_float(TR("Limite do estique"), &m->stretch_max, 0.01f, 1.0f, 4.0f, "%.2fx");
            ui_tooltip(TR("Até quanto o IK estica além do comprimento do membro (com IK_Stretch em 1)"), -1);
        }
        if (m->type == RMOD_LEG) changed |= flag_check(TR("Rotação do pé"), m, RMF_FOOT_ROLL);
        if (ui_button(TR("Corrigir rolagem"), ICON_NONE, -1.0f)) app_autorig_fix_roll(app, a, bone);
        ui_tooltip(TR("O eixo X de cada osso da cadeia passa a ser o eixo da dobra (o que o IK precisa)"), -1);
        break;
    }
    case RMOD_FINGER:
        changed |= flag_check(TR("IK também"), m, RMF_IK);
        changed |= flag_check(TR("B-Bones"), m, RMF_BBONES);
        if (m->flags & RMF_BBONES) changed |= segments_field(m, TR("Segmentos"));
        if (n >= 2 && ui_button(TR("Corrigir rolagem"), ICON_NONE, -1.0f)) app_autorig_fix_roll(app, a, bone);
        break;
    case RMOD_CHAIN:
        changed |= flag_check(TR("Spline IK"), m, RMF_SPLINE);
        changed |= flag_check(TR("B-Bones"), m, RMF_BBONES);
        if (m->flags & RMF_BBONES) changed |= segments_field(m, TR("Segmentos"));
        break;
    case RMOD_BASIC: changed |= flag_check(TR("Osso de deformação"), m, RMF_DEFORM); break;
    case RMOD_AIM:
        changed |= flag_check(TR("Osso de deformação"), m, RMF_DEFORM);
        changed |= ui_prop_text(TR("Alvo comum"), m->target, (int)sizeof m->target);
        ui_tooltip(TR("Olhos com o mesmo alvo comum olham juntos para ele (vazio: cada um tem só o seu)"), -1);
        break;
    case RMOD_LIPS:
        changed |= flag_check(TR("Lábios grudentos e zíper"), m, RMF_STICKY);
        ui_tooltip(TR("As propriedades Sticky (os lábios grudam ao abrir a mandíbula) e Zip (fecham do canto para o meio)"), -1);
        changed |= ui_prop_text(TR("Mandíbula"), m->target, (int)sizeof m->target);
        ui_tooltip(TR("O osso da mandíbula (módulo Mandíbula): o lábio de baixo segue ele, os cantos a metade"), -1);
        igTextDisabled("%s", TR("Cadeias filhas: lip.T.L, lip.T.R, lip.B.L, lip.B.R (do meio ao canto)"));
        break;
    case RMOD_EYELID:
        changed |= ui_prop_text(TR("Olho"), m->target, (int)sizeof m->target);
        ui_tooltip(TR("O osso do olho: as pálpebras giram em volta do centro dele e seguem a rotação dele"), -1);
        igTextDisabled("%s", TR("Esta é a pálpebra de cima (do canto interno ao externo); a de baixo tem o mesmo nome com .B"));
        break;
    case RMOD_CHEEK: changed |= flag_check(TR("Segue o canto da boca"), m, RMF_FOLLOW); break;
    case RMOD_TONGUE:
        changed |= flag_check(TR("B-Bones"), m, RMF_BBONES);
        if (m->flags & RMF_BBONES) changed |= segments_field(m, TR("Segmentos"));
        break;
    default: break;
    }
    if (changed && ui_prop_edited()) undo_push(app, N_("Opções do módulo"));
    if (m->type) {
        if (n > 0) igTextDisabled(TR("Cadeia: %d osso(s), %s > %s"), n, a->bones[chain[0]].name, a->bones[chain[n - 1]].name);
        AutorigIssue is[32];
        int ni = autorig_validate(a, is, 32);
        for (int i = 0; i < ni && i < 32; i++) {
            bool mine = is[i].bone == bone;
            for (int k = 0; k < n && !mine; k++) mine = is[i].bone == chain[k];
            if (mine) issue_text(&is[i]);
        }
    }
    ui_panel_end();
}

// ---------------------------------------------------------------------------
// Data tab: Generate
// ---------------------------------------------------------------------------

void ui_autorig_armature_panel(App* app, Armature* a) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igSeparatorText(TR("Auto-rig"));
    if (a->autorig_rig) {
        int meta = app_autorig_meta_object(app);
        RigModuleInfo mods[128];
        int n = autorig_modules(a, mods, 128);
        igTextDisabled(TR("Rig gerado: %d módulos, %d ossos"), n, a->bone_count);
        if (meta >= 0) igTextDisabled(TR("Meta-rig: %s"), s->objects[meta].name);
        igBeginDisabled(meta < 0);
        if (ui_button(TR("Regenerar rig"), ICON_ARMATURE, -1.0f)) app_autorig_generate(app);
        igEndDisabled();
        ui_tooltip(TR("Refaz o rig a partir do meta-rig, mantendo malhas, pesos, keys, pose e os botões do seletor"), -1);
        if (ui_button(TR("Reposicionar o seletor"), ICON_NONE, -1.0f)) {
            autorig_picker_layout(a, true);
            picker_clear(a); // the edited layout too
            undo_push(app, N_("Reposicionar o seletor"));
        }
        ui_tooltip(TR("Os botões do Seletor de personagem voltam às posições dos ossos (a disposição editada é descartada)"), -1);
        return;
    }
    int modules = 0;
    for (int b = 0; b < a->bone_count; b++) modules += a->bones[b].rigmod.type != RMOD_NONE;
    if (!modules) {
        igTextWrapped("%s", TR("Dê um tipo de módulo aos ossos (aba Osso > Módulo do rig) ou adicione um meta-rig pronto "
                               "(Adicionar > Armature)."));
        return;
    }
    AutorigIssue is[64];
    int ni = autorig_validate(a, is, 64), errors = 0;
    for (int i = 0; i < ni && i < 64; i++) errors += is[i].level == AUTORIG_ISSUE_ERROR;
    igTextDisabled(TR("%d módulo(s), %d aviso(s)"), modules, ni);
    for (int i = 0; i < ni && i < 6; i++) {
        char line[200];
        snprintf(line, sizeof line, "%s: %s", a->bones[is[i].bone].name, is[i].text);
        AutorigIssue show = is[i];
        snprintf(show.text, sizeof show.text, "%s", line);
        issue_text(&show);
    }
    bool regen = false;
    for (int i = 0; i < s->object_count && a->autorig_target[0]; i++) regen |= strcmp(s->objects[i].name, a->autorig_target) == 0;
    igBeginDisabled(errors > 0);
    if (ui_button(regen ? TR("Regenerar rig") : TR("Gerar rig"), ICON_ARMATURE, -1.0f)) app_autorig_generate(app);
    igEndDisabled();
    ui_tooltip(TR("Cria (ou refaz) a armature do rig: controles, mecanismo (MCH) e ossos de deformação (DEF); o lado R "
                  "vem do L"),
               -1);
    ui_prop_text(TR("Objeto do rig"), a->autorig_target, (int)sizeof a->autorig_target);
    if (ui_prop_edited()) undo_push(app, N_("Objeto do rig"));
    (void)sc;
}

// ---------------------------------------------------------------------------
// Viewport: the modules of a meta-rig in Edit Mode
// ---------------------------------------------------------------------------

void ui_autorig_viewport(App* app, ImDrawList* dl) {
    Scene* s = &app->scene;
    if (app->mode != MODE_EDIT || app->edit_object < 0) return;
    const Object* o = &s->objects[app->edit_object];
    const Armature* a = object_armature_c(s, o);
    if (!a || a->autorig_rig) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    mat4 m = object_matrix(o);
    bool any = false;
    struct LabelAt {
        int type;
        float x, y;
    } labels[64];
    int nlabels = 0;
    for (int b = 0; b < a->bone_count; b++) {
        int type = a->bones[b].rigmod.type;
        if (!type) continue;
        any = true;
        int chain[TL_RIG_CHAIN + 64];
        int n = autorig_module_chain(a, b, chain, TL_RIG_CHAIN);
        n += autorig_module_extra(a, b, chain + n, 64); // the lower lid, the lip chains
        ImU32 col = module_color(type, 0.85f);
        for (int k = 0; k < n; k++) {
            const Bone* x = &a->bones[chain[k]];
            if (!armature_bone_visible(a, chain[k])) continue;
            float hx, hy, tx, ty;
            if (!view3d_project(v, mat4_mul_point(m, x->head), &hx, &hy) || !view3d_project(v, mat4_mul_point(m, x->tail), &tx, &ty))
                continue;
            ImDrawList_AddLine(dl, V2(hx, hy), V2(tx, ty), col, 4.0f * sc);
        }
        const Bone* x = &a->bones[b];
        float lx, ly;
        if (!view3d_project(v, mat4_mul_point(m, v3_scale(v3_add(x->head, x->tail), 0.5f)), &lx, &ly)) continue;
        const char* label = TR(rig_module_type_name(type));
        ImVec2_c ts = igCalcTextSize(label, NULL, false, -1.0f);
        ImVec2_c p = V2(lx + 8 * sc, ly - ts.y - 6 * sc);
        // modules of a type close together on screen (the fingers of a hand) share one label
        bool near = false;
        for (int i = 0; i < nlabels && !near; i++)
            near = labels[i].type == type && fabsf(labels[i].x - p.x) < ts.x && fabsf(labels[i].y - p.y) < 2.0f * ts.y;
        if (near) continue;
        if (nlabels < 64) labels[nlabels++] = (struct LabelAt){ type, p.x, p.y };
        ImDrawList_AddRectFilled(dl, V2(p.x - 4 * sc, p.y - 2 * sc), V2(p.x + ts.x + 4 * sc, p.y + ts.y + 2 * sc),
                                 COL32(20, 20, 24, 200), 3 * sc, 0);
        ImDrawList_AddRect(dl, V2(p.x - 4 * sc, p.y - 2 * sc), V2(p.x + ts.x + 4 * sc, p.y + ts.y + 2 * sc), col, 3 * sc, 1.0f, 0);
        ImDrawList_AddText_Vec2(dl, p, COL32(240, 240, 240, 255), label, NULL);
    }
    if (!any) return;
    AutorigIssue is[32];
    int ni = autorig_validate(a, is, 32);
    for (int i = 0; i < ni && i < 32; i++) {
        const Bone* x = &a->bones[is[i].bone];
        float lx, ly;
        if (!view3d_project(v, mat4_mul_point(m, v3_scale(v3_add(x->head, x->tail), 0.5f)), &lx, &ly)) continue;
        char text[180];
        snprintf(text, sizeof text, "! %s", is[i].text);
        ImVec2_c ts = igCalcTextSize(text, NULL, false, 320 * sc);
        ImVec2_c p = V2(lx + 8 * sc, ly + 6 * sc);
        ImU32 col = is[i].level == AUTORIG_ISSUE_ERROR ? COL32(255, 105, 95, 255) : COL32(255, 185, 75, 255);
        ImDrawList_AddRectFilled(dl, V2(p.x - 4 * sc, p.y - 2 * sc), V2(p.x + ts.x + 4 * sc, p.y + ts.y + 2 * sc),
                                 COL32(30, 20, 15, 215), 3 * sc, 0);
        ImDrawList_AddText_FontPtr(dl, NULL, 0.0f, p, col, text, NULL, 320 * sc, NULL);
    }
}

// ---------------------------------------------------------------------------
// Sidebar: the animator's Rig tools
// ---------------------------------------------------------------------------

static int s_snap_mode;         // 0 snap, 1 snap + key, 2 snap + key on the range
static int s_range[2] = { 1, 250 };
static bool s_range_set, s_keep = true;

// A property of a module's holder as a slider (0..1 or its soft range); keyed on release with auto-keying.
static void prop_slider(App* app, int obj, const char* bone, const char* prop, const char* label, const char* fmt) {
    Scene* s = &app->scene;
    int pi = rig_prop_find(s, obj, bone, prop);
    if (pi < 0) return;
    CustomProp* p = &s->rig.props[pi];
    float v = p->value;
    igPushID_Str(prop);
    ui_next_hard_range(p->min, p->max > p->min ? p->max : p->min); // typed: the property's own limits
    if (ui_prop_slider_float(label, &v, p->soft_min, p->soft_max, fmt)) {
        p->value = rig_prop_clamp(p, v);
        scene_update_world(s);
    }
    if (ui_prop_edited()) {
        if (app->autokey) anim_key_prop(s, obj, bone, prop, p->value, (float)s->frame_current, s->layer_active);
        app_anim_changed(app);
        undo_push(app, N_("Propriedade do rig"));
    }
    igPopID();
}

static void module_tools_body(App* app, int obj, Armature* a, const RigModuleInfo* m);

static void space_combo(App* app, int obj, const char* bone, const char* label) {
    Scene* s = &app->scene;
    int pi = rig_prop_find(s, obj, bone, "Space");
    if (pi < 0) return;
    char names[8][32];
    int n = autorig_space_names(s, obj, bone, "Space", names, 8);
    if (n <= 0) return;
    const char* items[8];
    for (int i = 0; i < n; i++) items[i] = names[i];
    int cur = (int)floorf(s->rig.props[pi].value + 0.5f);
    igPushID_Str(bone);
    if (ui_prop_combo(label, &cur, items, n)) app_autorig_set_prop(app, bone, "Space", (float)cur, s_keep);
    igPopID();
}

static void module_tools(App* app, int obj, Armature* a, const RigModuleInfo* m) {
    module_tools_body(app, obj, a, m);
}

bool ui_autorig_module_tools(App* app, int obj, Armature* a, int module) {
    RigModuleInfo mods[128];
    int n = autorig_modules(a, mods, 128);
    for (int i = 0; i < n; i++)
        if (mods[i].id == module) {
            module_tools(app, obj, a, &mods[i]);
            return true;
        }
    return false;
}

static void module_tools_body(App* app, int obj, Armature* a, const RigModuleInfo* m) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igPushID_Int(m->id);
    igSeparatorText(m->name);
    const char* holder = m->holder >= 0 ? a->bones[m->holder].name : NULL;
    if (holder && rig_prop_find(s, obj, holder, "IK_FK") >= 0) {
        prop_slider(app, obj, holder, "IK_FK", TR("IK / FK"), "%.2f");
        float w = (igGetContentRegionAvail().x - 4 * sc) * 0.5f;
        bool spline = m->type == RMOD_SPINE || m->type == RMOD_CHAIN;
        if (ui_button(spline ? TR("Curva -> FK") : TR("IK -> FK"), ICON_NONE, w)) app_autorig_snap(app, m->id, true, s_snap_mode, s_range[0], s_range[1]);
        ui_tooltip(TR("Os controles FK vão para a pose atual e o módulo passa para FK, sem pular"), -1);
        if (!spline) {
            igSameLine(0, 4 * sc);
            if (ui_button(TR("FK -> IK"), ICON_NONE, w)) app_autorig_snap(app, m->id, false, s_snap_mode, s_range[0], s_range[1]);
            ui_tooltip(TR("O controle IK e o polo vão para a pose FK e o módulo passa para IK, sem pular"), -1);
        }
    }
    if (holder) {
        prop_slider(app, obj, holder, "IK_Stretch", TR("Estique do IK"), "%.2f");
        prop_slider(app, obj, holder, "Curl", TR("Curl"), "%.2f");
        prop_slider(app, obj, holder, "Isolate", TR("Isolar rotação"), "%.2f");
        prop_slider(app, obj, holder, "Roll", TR("Rolar o pé"), "%.0f°");
        prop_slider(app, obj, holder, "Heel", TR("Calcanhar"), "%.0f°");
        prop_slider(app, obj, holder, "Tip", TR("Ponta do pé"), "%.0f°");
        prop_slider(app, obj, holder, "Ball", TR("Bola do pé"), "%.0f°");
        prop_slider(app, obj, holder, "Blink", TR("Piscar"), "%.2f");
        prop_slider(app, obj, holder, "Blink_Line", TR("Linha do piscar"), "%.2f");
        prop_slider(app, obj, holder, "Follow", TR("Seguir o olho"), "%.2f");
        prop_slider(app, obj, holder, "Sticky", TR("Lábios grudentos"), "%.2f");
    }
    if (m->type == RMOD_LIPS) { // the corners hold their side's Zip
        prop_slider(app, obj, "lip_corner.L", "Zip", TR("Zíper (esquerdo)"), "%.2f");
        prop_slider(app, obj, "lip_corner.R", "Zip", TR("Zíper (direito)"), "%.2f");
    }
    if (m->ik_ctrl >= 0) space_combo(app, obj, a->bones[m->ik_ctrl].name, TR("Espaço do IK"));
    if (m->pole >= 0) space_combo(app, obj, a->bones[m->pole].name, TR("Espaço do polo"));
    if (ui_button(TR("Selecionar controles"), ICON_NONE, -1.0f)) {
        autorig_select_module(a, m->id, igGetIO_Nil()->KeyShift);
        undo_push(app, N_("Selecionar ossos"));
    }
    ui_tooltip(TR("Seleciona os controles do módulo (Shift soma à seleção)"), -1);
    igPopID();
}

bool ui_autorig_sidebar(App* app, int obj, Armature* a) { return ui_autorig_sidebar_ex(app, obj, a, true); }

bool ui_autorig_sidebar_ex(App* app, int obj, Armature* a, bool collections) {
    if (!a || !a->autorig_rig) return false;
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (!s_range_set) {
        s_range[0] = s->frame_start;
        s_range[1] = s->frame_end;
        s_range_set = true;
    }
    RigModuleInfo mods[128];
    int n = autorig_modules(a, mods, 128);
    // the modules of the selected bones (the active one first)
    int shown = 0;
    int act = a->active >= 0 ? a->bones[a->active].rig_module : -1;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            const RigModuleInfo* m = &mods[i];
            bool sel = false;
            for (int b = 0; b < a->bone_count && !sel; b++) sel = a->bones[b].rig_module == m->id && a->bones[b].select;
            if (pass == 0 ? m->id != act : (m->id == act || !sel)) continue;
            if (m->holder < 0 && m->ik_ctrl < 0) continue; // nothing to set
            module_tools(app, obj, a, m);
            shown++;
        }
    if (!shown) igTextDisabled("%s", TR("Selecione um controle para ver as opções do módulo dele."));
    // snapping options
    igSeparatorText(TR("Snap"));
    const char* modes[3] = { TR("Só trocar"), TR("Trocar + key no quadro"), TR("Trocar + key no intervalo") };
    igSetNextItemWidth(-1.0f);
    igCombo_Str_arr("##snapmode", &s_snap_mode, modes, 3, -1);
    if (s_snap_mode == 2) {
        igSetNextItemWidth(-1.0f);
        igDragInt2("##snaprange", s_range, 0.2f, -100000, 100000, "%d", 0);
    }
    igCheckbox(TR("Manter a posição ao trocar de espaço"), &s_keep);
    // selection and collections
    igSeparatorText(TR("Seleção"));
    float w = (igGetContentRegionAvail().x - 8 * sc) / 3.0f;
    static const char* sides[3] = { N_("Centro"), N_("Esquerda"), N_("Direita") };
    static const int order[3] = { 1, 0, 2 }; // laid out left, center, right
    for (int i = 0; i < 3; i++) {
        int which = order[i];
        if (i) igSameLine(0, 4 * sc);
        igPushID_Int(which);
        if (ui_button(TR(sides[which]), ICON_NONE, w)) {
            autorig_select_side(a, which, igGetIO_Nil()->KeyShift);
            undo_push(app, N_("Selecionar ossos"));
        }
        igPopID();
    }
    ui_tooltip(TR("Seleciona os controles do lado (Shift soma à seleção)"), -1);
    if (collections) {
        if (ui_panel_begin("rigcolls", TR("Coleções de ossos"), false, NULL)) {
            for (int c = 0; c < a->collection_count; c++) {
                igPushID_Int(c);
                if (igCheckbox(a->collections[c].name, &a->collections[c].visible)) undo_push(app, N_("Visibilidade da coleção"));
                igPopID();
            }
        }
        ui_panel_end();
    }
    return true;
}

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------

void ui_autorig_menu_items(App* app) {
    int meta = app_autorig_meta_object(app);
    const Armature* a = meta >= 0 ? object_armature_c(&app->scene, &app->scene.objects[meta]) : NULL;
    bool regen = a && a->autorig_target[0];
    if (ui_menu_item(ICON_ARMATURE, regen ? TR("Regenerar rig") : TR("Gerar rig"), -1, false, meta >= 0)) app_autorig_generate(app);
}
