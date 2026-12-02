// Pipeline windows (pipeline.h): File > Link / Append (the file, the role of its department, layer, light proxy) and
// File > Pipeline (this file's department and what it may override, the linked files with their state, the active
// object's overrides).
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "i18n.h"
#include "pipeline.h"
#include "platform.h"
#include "ui.h"

static struct {
    bool open, append;
    char path[TL_PIPE_PATH_LEN];
    PipeLinkOptions opt;
} s_link;
static bool s_win;

static bool begin_window(const char* title, bool* open, float w) {
    float s = ui_s();
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowSizeConstraints(V2(w * s, 0), V2(w * s, vp->Size.y * 0.9f), NULL, NULL);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing,
                       V2(0.5f, 0.5f));
    return igBegin(title, open,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
}

static ImU32 status_color(int status) {
    switch (status) {
    case PIPE_STATUS_OK: return COL32(110, 200, 110, 255);
    case PIPE_STATUS_OUTDATED: return COL32(230, 200, 70, 255);
    case PIPE_STATUS_CONFLICT: return COL32(240, 140, 50, 255);
    default: return COL32(235, 85, 75, 255);
    }
}

static bool role_combo(const char* id, int* role, bool general) {
    bool changed = false;
    igSetNextItemWidth(200 * ui_s());
    if (igBeginCombo(id, TR(pipe_role_name(*role)), 0)) {
        for (int r = general ? 0 : 1; r < PIPE_ROLE_COUNT; r++)
            if (igSelectable_Bool(TR(pipe_role_name(r)), r == *role, 0, V2(0, 0))) {
                *role = r;
                changed = true;
            }
        igEndCombo();
    }
    return changed;
}

void app_pipeline_link_dialog(App* app, bool append) {
    char path[TL_PIPE_PATH_LEN];
    snprintf(path, sizeof path, "%s", s_link.path[0] ? s_link.path : app->filepath);
    if (!platform_file_dialog(app->window, false, FILE_KIND_SCENE, path, sizeof path)) return;
    snprintf(s_link.path, sizeof s_link.path, "%s", path);
    s_link.append = append;
    int dep = app->scene.pipe ? app->scene.pipe->department : PIPE_ROLE_GENERAL;
    int role = s_link.opt.role ? s_link.opt.role : PIPE_ROLE_MODEL;
    pipe_link_options_default(&s_link.opt, dep, role);
    if (!app->filepath[0]) s_link.opt.relative = false; // relative to what: the file isn't saved yet
    s_link.open = true;
}

void app_pipeline_window(App* app) {
    (void)app;
    s_win = true;
}

void ui_pipeline_file_menu(App* app) {
    if (ui_menu_item(ICON_PIPE_LINK, TR("Ligar..."), KM_FILE_LINK, false, true)) app_pipeline_link_dialog(app, false);
    ui_tooltip(TR("Liga um .tlend de outro departamento: os objetos vêm de lá e acompanham as mudanças do arquivo; "
                  "aqui só o que o seu departamento pode sobrescrever"), -1);
    if (ui_menu_item(ICON_IMPORT, TR("Anexar..."), KM_FILE_APPEND, false, true)) app_pipeline_link_dialog(app, true);
    ui_tooltip(TR("Copia os objetos de um .tlend para este arquivo (sem link)"), -1);
    const PipelineData* p = app->scene.pipe;
    int out = 0;
    for (int i = 0; p && i < p->lib_count; i++) out += p->libs[i].status != PIPE_STATUS_OK;
    char label[96];
    if (out) snprintf(label, sizeof label, TR("Pipeline (%d para revisar)..."), out);
    else snprintf(label, sizeof label, "%s", TR("Pipeline..."));
    if (ui_menu_item(ICON_PIPE_LAYERS, label, -1, false, true)) s_win = true;
}

static void link_window(App* app) {
    if (!s_link.open) return;
    if (!begin_window(s_link.append ? TR_ID("Anexar arquivo") : TR_ID("Ligar arquivo"), &s_link.open, 560)) {
        igEnd();
        return;
    }
    float s = ui_s();
    igSeparatorText(TR("Arquivo"));
    igSetNextItemWidth(-90 * s);
    igInputText("##pipe_path", s_link.path, sizeof s_link.path, 0, NULL, NULL);
    igSameLine(0, 4 * s);
    if (ui_button(TR("Procurar..."), ICON_FILE_OPEN, 0)) {
        char path[TL_PIPE_PATH_LEN];
        snprintf(path, sizeof path, "%s", s_link.path);
        if (platform_file_dialog(app->window, false, FILE_KIND_SCENE, path, sizeof path))
            snprintf(s_link.path, sizeof s_link.path, "%s", path);
    }
    if (!s_link.append) {
        igSeparatorText(TR("O que é este arquivo"));
        int dep = app->scene.pipe ? app->scene.pipe->department : PIPE_ROLE_GENERAL;
        if (role_combo("##pipe_role", &s_link.opt.role, false)) {
            bool rel = s_link.opt.relative;
            pipe_link_options_default(&s_link.opt, dep, s_link.opt.role);
            s_link.opt.relative = rel;
        }
        ui_tooltip(TR("O departamento que fez o arquivo: decide o que ele traz como camada"), -1);
        igCheckbox(TR("Como camada"), &s_link.opt.layer);
        ui_tooltip(TR("Os objetos que já existem (de outro link) recebem só o que este papel traz (textura: UVs e "
                      "materiais; rig: pesos e shape keys...); os outros entram novos. As camadas finais do lighting e "
                      "do render"), -1);
        igCheckbox(TR("Proxy leve"), &s_link.opt.proxy);
        ui_tooltip(TR("Malhas reduzidas (com os pesos e shape keys) e materiais simples: o arquivo de animação fica leve; "
                      "a malha cheia continua no arquivo de origem"), -1);
        if (s_link.opt.proxy) {
            igSameLine(0, 10 * s);
            igSetNextItemWidth(140 * s);
            float pct = s_link.opt.proxy_ratio * 100.0f;
            if (igDragFloat("##pipe_ratio", &pct, 0.5f, 2.0f, 90.0f, TR("%.0f%% dos vértices"), 0)) s_link.opt.proxy_ratio = pct / 100.0f;
        }
        // I46: the reference's namespace (the same file linked again needs one)
        igSetNextItemWidth(160 * s);
        igInputText(TR("Namespace"), s_link.opt.ns, sizeof s_link.opt.ns, 0, NULL, NULL);
        ui_tooltip(TR("Prefixo dos nomes desta referência (herói:Corpo). Com namespaces o mesmo arquivo pode ser ligado mais de uma vez: dois do mesmo personagem, cada um com as edições dele. Só letras, números e _. Vazio: os nomes como estão no arquivo."), -1);
        igSameLine(0, 8 * s);
        igBeginDisabled(!s_link.path[0]);
        if (ui_button(TR("Sugerir"), ICON_NONE, 0))
            pipeline_free_namespace(&app->scene, app->filepath[0] ? app->filepath : NULL, s_link.path, s_link.opt.ns, s_link.opt.ns, sizeof s_link.opt.ns);
        igEndDisabled();
        ui_tooltip(TR("Um namespace livre a partir do nome do arquivo (ou do que está escrito)"), -1);
        igBeginDisabled(!app->filepath[0]);
        igCheckbox(TR("Caminho relativo"), &s_link.opt.relative);
        igEndDisabled();
        ui_tooltip(app->filepath[0] ? TR("Grava o caminho relativo a este arquivo (//..): a pasta do projeto pode mudar de lugar")
                                    : TR("Salve este arquivo antes para usar caminhos relativos"), -1);
        igTextDisabled(TR("Departamento deste arquivo: %s (Arquivo > Pipeline)"), TR(pipe_role_name(dep)));
    } else {
        igTextDisabled("%s", TR("Os objetos entram como cópias locais (nomes repetidos ganham .001)."));
    }
    igSeparator();
    bool can = s_link.path[0] != 0;
    igBeginDisabled(!can);
    if (ui_button(s_link.append ? TR("Anexar") : TR("Ligar"), s_link.append ? ICON_IMPORT : ICON_PIPE_LINK, 0)) {
        bool ok = s_link.append ? app_pipeline_append(app, s_link.path) : app_pipeline_link(app, s_link.path, &s_link.opt);
        if (ok) {
            s_link.open = false;
            if (!s_link.append) s_win = true;
        }
    }
    igEndDisabled();
    igSameLine(0, 6 * s);
    if (ui_button(TR("Cancelar"), ICON_NONE, 0)) s_link.open = false;
    igEnd();
}

static void stage_strip(const PipelineData* p) {
    // Modeling > Texturing / Rigging > Animation > FX > Lighting > Render, the file's stage lit, its links under theirs
    static const int roles[] = { PIPE_ROLE_MODEL, PIPE_ROLE_TEXTURE, PIPE_ROLE_RIG, PIPE_ROLE_ANIM, PIPE_ROLE_FX,
                                 PIPE_ROLE_LIGHTING, PIPE_ROLE_RENDER };
    float s = ui_s();
    for (int k = 0; k < (int)(sizeof roles / sizeof roles[0]); k++) {
        int r = roles[k];
        if (k) {
            igSameLine(0, 3 * s);
            igTextDisabled(r == PIPE_ROLE_RIG ? "/" : ">");
            igSameLine(0, 3 * s);
        }
        int links = 0;
        for (int i = 0; p && i < p->lib_count; i++) links += p->libs[i].role == r;
        bool here = p && p->department == r;
        ImU32 col = here ? COL32(120, 170, 255, 255) : links ? COL32(220, 220, 220, 255) : COL32(130, 130, 130, 255);
        igPushStyleColor_U32(ImGuiCol_Text, col);
        if (links) igText("%s (%d)", TR(pipe_role_label(r)), links);
        else igText("%s", TR(pipe_role_label(r)));
        igPopStyleColor(1);
        if (igIsItemHovered(0))
            igSetTooltip("%s", here ? TR("O departamento deste arquivo") : links ? TR("Arquivos ligados desta etapa") : TR(pipe_role_name(r)));
    }
}

static void libs_table(App* app, PipelineData* p) {
    float s = ui_s();
    if (!p || !p->lib_count) {
        igTextDisabled("%s", TR("Nenhum arquivo ligado. Arquivo > Ligar... (Ctrl+Alt+O)"));
        return;
    }
    int remove = -1, local = -1;
    if (igBeginTable("##pipe_libs", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit,
                     V2(0, 0), 0)) {
        igTableSetupColumn(TR("Função"), 0, 0, 0);
        igTableSetupColumn(TR("Arquivo"), ImGuiTableColumnFlags_WidthStretch, 0, 0);
        igTableSetupColumn(TR("Estado"), 0, 0, 0);
        igTableSetupColumn(TR("Versão"), 0, 0, 0);
        igTableSetupColumn(TR("Objetos"), 0, 0, 0);
        igTableSetupColumn("##acts", 0, 0, 0);
        igTableHeadersRow();
        for (int i = 0; i < p->lib_count; i++) {
            PipeLib* L = &p->libs[i];
            igPushID_Int(i);
            igTableNextRow(0, 0);
            igTableNextColumn();
            igText("%s%s", TR(pipe_role_label(L->role)), L->layer ? TR(" (camada)") : "");
            if (L->proxy) {
                igSameLine(0, 4 * s);
                igTextDisabled("%s", TR("proxy"));
            }
            igTableNextColumn();
            igText("%s", pipe_lib_file_name(L));
            if (igIsItemHovered(0)) igSetTooltip("%s\n%s", L->path, L->abs_path);
            igTableNextColumn();
            igPushStyleColor_U32(ImGuiCol_Text, status_color(L->status));
            igText("%s", TR(pipe_status_name(L->status)));
            igPopStyleColor(1);
            if (L->message[0] && igIsItemHovered(0)) igSetTooltip("%s", TR(L->message));
            igTableNextColumn();
            igText("%d", L->version);
            igTableNextColumn();
            igText("%d", L->objects);
            if (L->change > 0.0f && igIsItemHovered(0))
                igSetTooltip(TR("Última recarga: a malha que mais mudou andou %.1f%% do tamanho"), L->change * 100.0f);
            igTableNextColumn();
            if (ui_button(TR("Recarregar"), ICON_PIPE_RELOAD, 0)) app_pipeline_reload(app, i);
            ui_tooltip(TR("Lê o arquivo de novo e mantém as sobrescritas (UVs, pesos e materiais seguem a malha nova)"), -1);
            igSameLine(0, 4 * s);
            if (ui_button(TR("Trocar..."), ICON_FILE_OPEN, 0)) {
                char path[TL_PIPE_PATH_LEN];
                snprintf(path, sizeof path, "%s", L->abs_path);
                if (platform_file_dialog(app->window, false, FILE_KIND_SCENE, path, sizeof path)) app_pipeline_relocate(app, i, path);
            }
            ui_tooltip(TR("Aponta o link para outro arquivo (outra versão do asset)"), -1);
            igSameLine(0, 4 * s);
            if (ui_button(TR("Tornar local"), ICON_NONE, 0)) local = i;
            ui_tooltip(TR("Os objetos ficam neste arquivo como dados próprios e o link sai"), -1);
            igSameLine(0, 4 * s);
            if (ui_button("##rm", ICON_TRASH, 0)) remove = i;
            ui_tooltip(TR("Remove o link e os objetos dele"), -1);
            if (L->message[0] && L->status != PIPE_STATUS_OK) {
                igTableNextRow(0, 0);
                igTableNextColumn();
                igTableNextColumn();
                igPushStyleColor_U32(ImGuiCol_Text, status_color(L->status));
                igTextWrapped("%s", TR(L->message));
                igPopStyleColor(1);
            }
            igPopID();
        }
        igEndTable();
    }
    if (remove >= 0) app_pipeline_unlink(app, remove, false);
    else if (local >= 0) app_pipeline_unlink(app, local, true);
}

static void active_object(App* app) {
    Scene* sc = &app->scene;
    float s = ui_s();
    int oi = sc->active;
    if (oi < 0 || oi >= sc->object_count) {
        igTextDisabled("%s", TR("Nenhum objeto ativo"));
        return;
    }
    int it = pipeline_object_item(sc, oi);
    if (it < 0) {
        igText(TR("%s: objeto deste arquivo"), sc->objects[oi].name);
        return;
    }
    const PipelineData* p = sc->pipe;
    const PipeItem* pi = &p->items[it];
    igText(TR("%s: ligado de %s"), sc->objects[oi].name, pi->lib >= 0 && pi->lib < p->lib_count ? pipe_lib_file_name(&p->libs[pi->lib]) : "?");
    if (strcmp(pi->lib_name, sc->objects[oi].name) != 0) igTextDisabled(TR("Na biblioteca: %s"), pi->lib_name);
    if (pi->flags & PIPE_ITEM_MISSING) {
        igPushStyleColor_U32(ImGuiCol_Text, status_color(PIPE_STATUS_ERROR));
        igTextWrapped("%s", TR("Saiu do arquivo de origem: fica como estava."));
        igPopStyleColor(1);
    }
    if (pi->flags & PIPE_ITEM_CHANGED) {
        igPushStyleColor_U32(ImGuiCol_Text, status_color(PIPE_STATUS_CONFLICT));
        igTextWrapped("%s", TR("A malha mudou muito na última recarga: confira UVs, pesos e materiais transferidos."));
        igPopStyleColor(1);
    }
    uint32_t ch = pipeline_object_changes(sc, oi), allow = pipeline_allowed(sc);
    int revert = -1;
    if (igBeginTable("##pipe_ov", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg, V2(0, 0), 0)) {
        for (int c = 0; c < PIPE_CAT_COUNT; c++) {
            bool changed = (ch >> c) & 1, may = (allow >> c) & 1;
            if (!changed && !may) continue;
            igTableNextRow(0, 0);
            igTableNextColumn();
            ui_icon(changed && may ? ICON_CHECKBOX_ON : ICON_CHECKBOX_OFF, may ? COL32(220, 220, 220, 255) : COL32(120, 120, 120, 255));
            igTableNextColumn();
            igText("%s", TR(pipe_cat_name(c)));
            igTableNextColumn();
            if (changed && may) {
                igPushID_Int(c);
                if (ui_button(TR("Devolver"), ICON_UNDO, 0)) revert = c;
                ui_tooltip(TR("Volta ao que o arquivo de origem tem (recarrega a biblioteca)"), -1);
                igPopID();
            } else if (changed) {
                igTextDisabled("%s", TR("mudado, mas não é do departamento: volta na recarga"));
            } else {
                igTextDisabled("%s", TR("pode sobrescrever"));
            }
        }
        igEndTable();
    }
    if (revert >= 0) app_pipeline_revert(app, oi, PIPE_BIT(revert));
    (void)s;
}

static void pipeline_window(App* app) {
    if (!s_win) return;
    if (!begin_window(TR_ID("Pipeline"), &s_win, 720)) {
        igEnd();
        return;
    }
    float s = ui_s();
    Scene* sc = &app->scene;
    PipelineData* p = sc->pipe;
    igSeparatorText(TR("Este arquivo"));
    int dep = p ? p->department : PIPE_ROLE_GENERAL;
    igText("%s", TR("Departamento"));
    igSameLine(0, 8 * s);
    if (role_combo("##pipe_dep", &dep, true)) app_pipeline_set_department(app, dep);
    ui_tooltip(TR("O que este arquivo faz no pipeline: decide o que ele pode sobrescrever nos objetos ligados"), -1);
    stage_strip(p);
    if (igTreeNodeEx_Str(TR("O que este departamento pode sobrescrever"), 0)) {
        uint32_t allow = pipeline_allowed(sc);
        uint32_t nallow = allow;
        if (igBeginTable("##pipe_allow", 3, ImGuiTableFlags_SizingStretchSame, V2(0, 0), 0)) {
            for (int c = 0; c < PIPE_CAT_COUNT; c++) {
                igTableNextColumn();
                bool on = (allow >> c) & 1;
                if (igCheckbox(TR(pipe_cat_name(c)), &on)) nallow = on ? nallow | PIPE_BIT(c) : nallow & ~PIPE_BIT(c);
            }
            igEndTable();
        }
        if (nallow != allow) {
            PipelineData* pd = scene_pipeline(sc);
            if (pd) {
                pd->allow = nallow;
                pd->revision++;
                app->modified = true;
            }
        }
        if (ui_button(TR("Restaurar o padrão do departamento"), ICON_UNDO, 0)) app_pipeline_set_department(app, dep);
        igTreePop();
    }
    if (p) {
        bool aut = p->auto_reload;
        if (igCheckbox(TR("Recarregar sozinho quando um arquivo ligado for salvo"), &aut)) {
            p->auto_reload = aut;
            app->modified = true;
        }
    }
    igSeparatorText(TR("Arquivos ligados"));
    libs_table(app, p);
    if (ui_button(TR("Ligar..."), ICON_PIPE_LINK, 0)) app_pipeline_link_dialog(app, false);
    if (p && p->lib_count) {
        igSameLine(0, 6 * s);
        if (ui_button(TR("Recarregar tudo"), ICON_PIPE_RELOAD, 0)) app_pipeline_reload(app, -1);
    }
    igSeparatorText(TR("Objeto ativo"));
    active_object(app);
    igEnd();
}

void ui_pipeline_draw(App* app) {
    link_window(app);
    pipeline_window(app);
}
