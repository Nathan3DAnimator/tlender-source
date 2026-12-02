// Rig performance panels: the profiler and Check Rig in Properties > Armature Data, Weight Paint's Weights menu
// (Limit Total, Normalize All), and the animator's options in the bone overlays popover (proxies, frozen deformation).
#include <stdio.h>
#include <string.h>

#include <stdlib.h>

#include "platform.h"
#include "rig_check.h"
#include "scene_eval.h"
#include "ui.h"

#define PROF_ROWS 40

static const ImVec4_c COL_ERROR = { 1.0f, 0.45f, 0.4f, 1.0f };
static const ImVec4_c COL_WARN = { 0.95f, 0.75f, 0.3f, 1.0f };

// A readable name of a profiler item or a Check Rig item's bone / constraint.
static void bone_con_label(const Scene* s, int object, int bone, int con, char* out, size_t cap) {
    const Armature* a = object >= 0 && object < s->object_count ? object_armature_c(s, &s->objects[object]) : NULL;
    if (!a || bone < 0 || bone >= a->bone_count) {
        snprintf(out, cap, "%s", object >= 0 && object < s->object_count ? s->objects[object].name : "?");
        return;
    }
    const Bone* b = &a->bones[bone];
    if (con < 0 || con >= b->con_count) {
        snprintf(out, cap, "%s", b->name);
        return;
    }
    // the type only when the name doesn't already say it
    const char* msgid = constraint_type_name(b->cons[con].type);
    if (strcmp(b->cons[con].name, msgid) == 0 || strcmp(b->cons[con].name, TR(msgid)) == 0)
        snprintf(out, cap, "%s > %s", b->name, b->cons[con].name);
    else
        snprintf(out, cap, "%s > %s (%s)", b->name, b->cons[con].name, TR(msgid));
}

static void profiler_panel(App* app, int object) {
    Scene* s = &app->scene;
    char hdr[96];
    snprintf(hdr, sizeof hdr, "%s###rigprofiler", TR("Profiler do rig"));
    if (!igCollapsingHeader_TreeNodeFlags(hdr, 0)) return;
    rig_profile_request(s, 0.5); // measured while the panel is open (the graph then runs serially)
    float sc = app->ui_scale;
    RigStats st = rig_stats(s);
    // the last evaluation that had work (in playback most UI frames have none)
    igText(TR("Grafo: %.3f ms (%d de %d nós), na última avaliação com trabalho"), st.busy_ms, st.busy_evaluated,
           st.nodes);
    const Renderer* r = &app->renderer;
    if (r->skin_ok && r->skin_on)
        igText(TR("Skinning na GPU: %d malha(s), %u vértices, %.3f ms de CPU"), r->skin_meshes, r->skin_verts, r->skin_ms);
    else
        igTextDisabled(TR("Deformação na CPU (skinning na GPU desligado)"));
    igTextDisabled(TR("ms por avaliação, os mais caros primeiro; clique para selecionar"));
    if (ui_button(TR("Zerar"), ICON_NONE, 0)) rig_profile_reset(s);
    RigProfItem items[PROF_ROWS];
    int n = rig_profile_items(s, object, items, PROF_ROWS);
    if (n == 0) {
        igTextDisabled(TR("Nada medido ainda: anime ou mova o rig."));
        return;
    }
    float h = igGetTextLineHeightWithSpacing() * (float)(n < 12 ? n + 1 : 13) + 6.0f * sc;
    ImGuiTableFlags fl = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
    if (!igBeginTable("##rigprof", 3, fl, V2(0, h), 0.0f)) return;
    igTableSetupScrollFreeze(0, 1);
    igTableSetupColumn(TR("Item"), ImGuiTableColumnFlags_WidthStretch, 0.0f, 0);
    igTableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 60.0f * sc, 0);
    igTableSetupColumn(TR("Vezes"), ImGuiTableColumnFlags_WidthFixed, 50.0f * sc, 0);
    igTableHeadersRow();
    for (int i = 0; i < n; i++) {
        const RigProfItem* it = &items[i];
        char label[200];
        if (it->kind == RIGPROF_DRIVER) {
            const Driver* d = &s->rig.drivers[it->driver];
            char ch[128];
            rig_channel_label(s, d->object, d->bone, d->channel, d->prop, ch, sizeof ch);
            snprintf(label, sizeof label, "%s %s", TR("Driver"), ch);
        } else {
            char bc[160];
            bone_con_label(s, it->object, it->bone, it->con, bc, sizeof bc);
            snprintf(label, sizeof label, "%s%s", bc, it->kind == RIGPROF_BONE ? " (FK)" : "");
        }
        igTableNextRow(0, 0);
        igTableNextColumn();
        igPushID_Int(i);
        if (igSelectable_Bool(label, false, ImGuiSelectableFlags_SpanAllColumns, V2(0, 0))) {
            if (it->kind == RIGPROF_DRIVER) ui_open_driver_editor(app, it->driver);
            else app_pose_select_bone(app, it->object, it->bone);
        }
        igPopID();
        igTableNextColumn();
        igText("%.4f", it->ms);
        igTableNextColumn();
        igText("%u", it->runs);
    }
    igEndTable();
}

static void issue_text(const Scene* s, const RigIssue* is, char* out, size_t cap) {
    const char* kind = TR(rig_check_kind_name(is->kind));
    char what[200] = "";
    switch (is->kind) {
    case RIGCHK_DRIVER_ERROR: {
        const Driver* d = &s->rig.drivers[is->driver];
        char ch[128];
        rig_channel_label(s, d->object, d->bone, d->channel, d->prop, ch, sizeof ch);
        const char* err = rig_driver_error(s, is->driver);
        snprintf(what, sizeof what, "%s: %s", ch, err ? err : "");
        break;
    }
    case RIGCHK_OVER_LIMIT:
    case RIGCHK_NOT_NORMALIZED:
        snprintf(what, sizeof what, TR("%s: %u vértices"), s->objects[is->object].name, is->count);
        break;
    case RIGCHK_ORPHAN_GROUP: {
        const Mesh* m = &s->meshes[s->objects[is->object].mesh];
        snprintf(what, sizeof what, "%s > %s", s->objects[is->object].name,
                 is->group >= 0 && is->group < m->vgroup_count ? m->vgroups[is->group].name : "?");
        break;
    }
    default: bone_con_label(s, is->object, is->bone, is->con, what, sizeof what); break;
    }
    snprintf(out, cap, "%s: %s", kind, what);
}

static void check_panel(App* app, int object) {
    Scene* s = &app->scene;
    char hdr[96];
    snprintf(hdr, sizeof hdr, "%s###rigcheck", TR("Verificar rig"));
    if (ui_charmap_check_wants_open()) igSetNextItemOpen(true, 0); // the in-app test of the character definition's report
    if (!igCollapsingHeader_TreeNodeFlags(hdr, 0)) return;
    float sc = app->ui_scale;
    ui_charmap_check_section(app, object); // the character definition's report (only with the pose tools on)
    if (ui_button(TR("Verificar rig"), ICON_NONE, 0)) app_rig_check(app, object);
    ui_tooltip(TR("Ciclos, alvos que faltam, drivers com erro, controles deformando, ossos de deformação sem pesos, "
                  "escala não uniforme, vértices acima do limite de influências, pesos que não somam 1 e grupos "
                  "sem osso"),
               -1);
    if (!app->rig_checked || app->rig_issue_arm != object) return;
    int fixable = 0;
    for (int i = 0; i < app->rig_issue_count; i++) fixable += app->rig_issues[i].fixable;
    if (fixable) {
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Corrigir tudo"), ICON_NONE, 0)) {
            app_rig_fix_all(app);
            return;
        }
        ui_tooltip(TR("Aplica todas as correções (limitar e normalizar pesos, tirar a deformação de controles e de ossos "
                      "sem pesos, remover grupos sem osso)"),
                   -1);
    }
    if (app->rig_issue_count == 0) {
        igTextColored(V4(0.5f, 0.85f, 0.5f, 1.0f), TR("Nenhum problema encontrado."));
        return;
    }
    float row = igGetFrameHeightWithSpacing();
    float h = row * (float)(app->rig_issue_count < 10 ? app->rig_issue_count : 10) + 6.0f * sc;
    if (igBeginChild_Str("##rigissues", V2(0, h), ImGuiChildFlags_None, 0)) {
        for (int i = 0; i < app->rig_issue_count; i++) {
            const RigIssue* is = &app->rig_issues[i];
            char text[400];
            issue_text(s, is, text, sizeof text);
            igPushID_Int(i);
            float fix_w = is->fixable ? igCalcTextSize(TR("Corrigir"), NULL, false, -1).x + 16.0f * sc : 0.0f;
            igPushStyleColor_Vec4(ImGuiCol_Text, rig_check_is_error(is->kind) ? COL_ERROR : COL_WARN);
            bool clicked = igSelectable_Bool(text, false, 0, V2(igGetContentRegionAvail().x - fix_w, 0));
            igPopStyleColor(1);
            ui_tooltip(TR("Clique para selecionar"), -1);
            if (clicked) app_rig_issue_select(app, i);
            if (is->fixable) {
                igSameLine(0, 4 * sc);
                if (igSmallButton(TR("Corrigir"))) {
                    app_rig_issue_fix(app, i);
                    igPopID();
                    break; // the list was checked again
                }
            }
            igPopID();
        }
    }
    igEndChild();
}

// The scene's evaluation (scene_eval.h): what the last evaluation did, the time of each stage and the cost of each
// object's deformation and modifier stack.
static void scene_profiler_panel(App* app) {
    Scene* s = &app->scene;
    char hdr[96];
    snprintf(hdr, sizeof hdr, "%s###sceneprofiler", TR("Profiler da cena"));
    if (!igCollapsingHeader_TreeNodeFlags(hdr, 0)) return;
    float sc = app->ui_scale;
    SceneEvalStats st = scene_eval_stats(s);
    int* isl = s->object_count > 0 ? malloc(sizeof *isl * (size_t)s->object_count) : NULL;
    int islands = isl ? scene_eval_islands(s, isl) : 0;
    igText(TR("Última avaliação: %.3f ms; %d de %d deformações refeitas"), st.ms, st.deformed, st.deform_nodes);
    if (st.deferred) igTextDisabled(TR("%d deformação(ões) ficaram para a GPU (skinning na GPU)"), st.deferred);
    if (st.busy_deformed)
        igText(TR("Última com deformações na CPU: %d malha(s) em %.3f ms (%s)"), st.busy_deformed, st.busy_deform_ms,
               st.busy_parallel ? TR("em paralelo") : TR("em série"));
    igText(TR("Ilhas (personagens e objetos soltos): %d; threads: %d"), islands, tl_pool_threads());
    static const char* modes[3] = { N_("Automático"), N_("Desligado"), N_("Ligado") };
    int mode = scene_eval_parallel_mode(s);
    igSetNextItemWidth(140.0f * sc);
    if (igBeginCombo(TR("Deformações em paralelo"), TR(modes[mode]), 0)) {
        for (int k = 0; k < 3; k++)
            if (igSelectable_Bool(TR(modes[k]), k == mode, 0, V2(0, 0))) scene_eval_set_parallel(s, k);
        igEndCombo();
    }
    ui_tooltip(TR("Malhas de personagens diferentes deformadas ao mesmo tempo, uma por thread. O resultado é o mesmo da "
                  "avaliação em série. Automático: quando duas ou mais malhas mudam na mesma avaliação."), -1);
    if (ui_button(TR("Zerar"), ICON_NONE, 0)) scene_eval_profile_reset(s);
    ImGuiTableFlags fl = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV;
    if (igBeginTable("##scenestages", 2, fl, V2(0, 0), 0.0f)) {
        igTableSetupColumn(TR("Etapa"), ImGuiTableColumnFlags_WidthStretch, 0.0f, 0);
        igTableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 60.0f * sc, 0);
        igTableHeadersRow();
        for (int k = 0; k < SCENE_STAGE_COUNT; k++) {
            float ms = scene_eval_stage_ms(s, k);
            if (ms <= 0.0f) continue;
            igTableNextRow(0, 0);
            igTableNextColumn();
            igTextUnformatted(TR(scene_stage_name(k)), NULL);
            igTableNextColumn();
            igText("%.4f", ms);
        }
        igEndTable();
    }
    SceneProfItem items[PROF_ROWS];
    int n = scene_eval_profile_items(s, items, PROF_ROWS);
    if (n == 0) {
        igTextDisabled(TR("Nenhum objeto medido ainda: anime ou mova um personagem."));
        free(isl);
        return;
    }
    igTextDisabled(TR("ms por avaliação de cada objeto, os mais caros primeiro; clique para selecionar"));
    float h = igGetTextLineHeightWithSpacing() * (float)(n < 12 ? n + 1 : 13) + 6.0f * sc;
    if (igBeginTable("##sceneprof", 4, fl | ImGuiTableFlags_ScrollY, V2(0, h), 0.0f)) {
        igTableSetupScrollFreeze(0, 1);
        igTableSetupColumn(TR("Objeto"), ImGuiTableColumnFlags_WidthStretch, 0.0f, 0);
        igTableSetupColumn(TR("Ilha"), ImGuiTableColumnFlags_WidthFixed, 40.0f * sc, 0);
        igTableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 60.0f * sc, 0);
        igTableSetupColumn(TR("Vezes"), ImGuiTableColumnFlags_WidthFixed, 50.0f * sc, 0);
        igTableHeadersRow();
        for (int i = 0; i < n; i++) {
            const SceneProfItem* it = &items[i];
            char label[160];
            snprintf(label, sizeof label, "%s (%s)", s->objects[it->object].name,
                     it->kind == SCENE_NODE_DEFORM ? TR("Deformação") : TR("Modificadores"));
            igTableNextRow(0, 0);
            igTableNextColumn();
            igPushID_Int(i);
            if (igSelectable_Bool(label, false, ImGuiSelectableFlags_SpanAllColumns, V2(0, 0)) && app->mode == MODE_OBJECT)
                scene_select_only(s, it->object);
            igPopID();
            igTableNextColumn();
            if (isl) igText("%d", isl[it->object] + 1);
            igTableNextColumn();
            igText("%.4f", it->ms);
            igTableNextColumn();
            igText("%u", it->runs);
        }
        igEndTable();
    }
    free(isl);
}

void ui_rig_perf_panels(App* app, int object) {
    profiler_panel(app, object);
    scene_profiler_panel(app);
    check_panel(app, object);
}

void ui_weights_menu(App* app) {
    float sc = app->ui_scale;
    if (ui_button(TR("Pesos"), ICON_NONE, 0)) igOpenPopup_Str("##weightsmenu", 0);
    ui_tooltip(TR("Limitar total e normalizar os pesos da malha pintada"), -1);
    if (!igBeginPopup("##weightsmenu", 0)) return;
    static bool deform_only = true;
    igCheckbox(TR("Só grupos de ossos de deformação"), &deform_only);
    igSetNextItemWidth(120.0f * sc);
    ui_slider_int("##limit", &app->weights_limit, 1, 8, TR("Limite %d"));
    if (igMenuItem_Bool(TR("Limitar total"), NULL, false, true)) app_weights_limit_total(app, app->weights_limit, deform_only);
    ui_tooltip(TR("Cada vértice fica com os seus maiores pesos (até o limite); os outros saem dos grupos"), -1);
    if (igMenuItem_Bool(TR("Normalizar tudo"), NULL, false, true)) app_weights_normalize_all(app, deform_only);
    ui_tooltip(TR("Os pesos de cada vértice passam a somar 1"), -1);
    igEndPopup();
}

void ui_anim_perf_options(App* app) {
    View3D* v = &app->view;
    float sc = app->ui_scale;
    igSeparatorText(TR("Ao animar"));
    static const char* const modes[PROXY_COUNT] = { N_("Malha inteira"), N_("Malha reduzida"), N_("Só os ossos") };
    const char* items[PROXY_COUNT] = { TR(modes[0]), TR(modes[1]), TR(modes[2]) };
    igSetNextItemWidth(200.0f * sc);
    igCombo_Str_arr("##animproxy", &v->anim_proxy, items, PROXY_COUNT, -1);
    ui_tooltip(TR("Nesta vista, durante a reprodução e as transformações no Modo Pose, as malhas deformadas aparecem "
                  "reduzidas (cerca de 1/8 dos triângulos) ou somem, deixando só os ossos"),
               -1);
    igCheckbox(TR("Pular deformação no arraste"), &app->rig_skip_deform_drag);
    ui_tooltip(TR("Arrastando ossos no Modo Pose, as malhas ficam paradas até soltar (todas as vistas)"), -1);
}
