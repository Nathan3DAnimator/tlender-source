// File > Import and File > Export: the two submenus of formats (default and special, io_formats.h), the Blender import
// window (detected version, contents and options), the Blender export window (target version and options) and the
// generic import/export windows of the interchange formats (the options each IoFormat asks for).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_export.h"
#include "blend_import.h"
#include "io_face_anim.h"
#include "io_formats.h"
#include "mtlx.h"
#include "usd_layers.h"
#include "platform.h"
#include "ui.h"

// Import window: the file was picked in the native dialog and probed; the settings last for the session.
static struct {
    bool init, open, done, ok;
    char path[TL_PATH_MAX];
    BlendFileInfo info;
    bool info_ok;
    char err[256];
    BlendImportOptions opt;
    char result[1024];
    bool as_scenes; // the file's scenes come in as new scenes of this file (with their view layers)
} s_imp;

// The import runs between frames (app_defer), where its progress can show while it works (app_busy.c).
static bool s_imp_queued; // a click waits for the end of the frame: a second click doesn't import twice

static void run_import_blend(App* app, void* user) {
    (void)user;
    s_imp_queued = false;
    s_imp.ok = s_imp.as_scenes ? app_import_blend_scenes(app, s_imp.path, &s_imp.opt, s_imp.result, sizeof s_imp.result)
                               : app_import_blend(app, s_imp.path, &s_imp.opt, s_imp.result, sizeof s_imp.result);
    s_imp.done = true;
}

// Export window.
static struct {
    bool init, open, done, ok;
    char path[TL_PATH_MAX];
    int target; // index into blend_export_target
    BlendExportOptions opt;
    BlendExportReport rep;
} s_exp;

static const char* file_name(const char* path) {
    const char* a = strrchr(path, '\\');
    const char* b = strrchr(path, '/');
    const char* n = a > b ? a : b;
    return n ? n + 1 : path;
}

static void begin_import_blend(App* app) {
    if (!s_imp.init) {
        s_imp.init = true;
        blend_import_options_default(&s_imp.opt);
        s_imp.opt.append = true;
    }
    char path[TL_PATH_MAX];
    snprintf(path, sizeof path, "%s", s_imp.path);
    if (!platform_file_dialog(app->window, false, FILE_KIND_BLEND, path, sizeof path)) return;
    snprintf(s_imp.path, sizeof s_imp.path, "%s", path);
    memset(&s_imp.info, 0, sizeof s_imp.info);
    s_imp.err[0] = '\0';
    s_imp.info_ok = blend_probe(path, &s_imp.info, s_imp.err, sizeof s_imp.err);
    s_imp.open = true;
    s_imp.done = false;
}

// The scene's file with another extension; an unsaved scene goes to Documents (not the program's folder).
static void default_export_path(App* app, const char* ext, int ext_len, char* out, size_t cap) {
    const char* home = getenv("USERPROFILE");
    if (app->filepath[0]) snprintf(out, cap, "%s", app->filepath);
    else if (home && home[0]) snprintf(out, cap, "%s\\Documents\\cena", home);
    else snprintf(out, cap, "cena");
    char* dot = strrchr(out, '.');
    char* sep = strrchr(out, '\\');
    if (dot && (!sep || dot > sep)) *dot = '\0';
    size_t n = strlen(out);
    snprintf(out + n, cap - n, ".%.*s", ext_len, ext);
}

static void begin_export_blend(App* app) {
    if (!s_exp.init) {
        s_exp.init = true;
        blend_export_options_default(&s_exp.opt);
        s_exp.target = blend_export_default_target();
    }
    s_exp.open = true;
    s_exp.done = false;
}

static void begin_import_format(App* app, const IoFormat* f);
static void begin_export_format(App* app, const IoFormat* f);

static void format_menu(App* app, bool export_menu) {
    for (int c = 0; c < IO_CAT_COUNT; c++) {
        if (!ui_begin_menu(ICON_NONE, TR(io_category_name((IoCategory)c, export_menu)), true)) continue;
        int n = io_format_count((IoCategory)c);
        for (int i = 0; i < n; i++) {
            const IoFormat* f = io_format_at((IoCategory)c, i);
            bool can = export_menu ? f->can_export : f->can_import;
            if (!can && f->id == IO_FMT_AEJSX) continue; // I40: a script for After Effects, never read back (no "coming soon")
            char label[128];
            snprintf(label, sizeof label, can ? "%s..." : "%s (%s)", f->name, TR("em breve"));
            if (ui_menu_item(export_menu ? ICON_EXPORT : ICON_IMPORT, label, -1, false, can)) {
                if (f->id == IO_FMT_BLEND) export_menu ? begin_export_blend(app) : begin_import_blend(app);
                else export_menu ? begin_export_format(app, f) : begin_import_format(app, f);
            }
            ui_tooltip(TR(f->tooltip), -1);
        }
        igEndMenu();
    }
}

// RG6: the RGB MoCap's face file (.txt ARKit) or a Live Link Face CSV onto the active mesh's shape keys
static void import_face_anim(App* app) {
    static char path[TL_PATH_MAX];
    int o = app->scene.active;
    if (o < 0 || o >= app->scene.object_count || app->scene.objects[o].type != OBJ_MESH) {
        app_set_status(app, "%s", TR("Selecione a malha com as shape keys do rosto antes de importar a animação do rosto."));
        return;
    }
    if (!platform_file_dialog_ext(app->window, false, TR("Rosto ARKit (RGB MoCap .txt, Live Link Face .csv)"), "txt;csv", path, sizeof path)) return;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    app->playing = false;
    FaceAnim f;
    FaceAnimReport r;
    char err[256] = "";
    if (!faceanim_load(path, &f, err, sizeof err) || !faceanim_apply(&app->scene, o, &f, 0.0f, &r, err, sizeof err)) {
        faceanim_free(&f);
        app_set_status(app, TR("Erro ao importar: %s"), err);
        return;
    }
    faceanim_free(&f);
    undo_push(app, N_("Importar animação do rosto"));
    app_set_status(app, TR("Rosto importado: %d quadros (%d a %d) em %d shape keys"), r.frames, r.first, r.last, r.matched);
}

void ui_file_io_menus(App* app) {
    if (ui_begin_menu(ICON_IMPORT, TR("Importar"), true)) {
        format_menu(app, false);
        if (ui_menu_item(ICON_IMPORT, TR("Animação do rosto (ARKit .txt / Live Link .csv)..."), -1, false, true)) import_face_anim(app);
        ui_tooltip(TR("A animação do rosto que o RGB MoCap grava ao lado do FBX (<nome>_face.txt) ou um CSV do Live Link Face, nas shape keys da malha "
                      "ativa (nomes ARKit ou conhecidos, como os do VRM)."),
                   -1);
        ui_bvh_menu_item(app, false); // only with the optional pose tools on
        igEndMenu();
    }
    if (ui_begin_menu(ICON_EXPORT, TR("Exportar"), true)) {
        format_menu(app, true);
        ui_bvh_menu_item(app, true);
        igEndMenu();
    }
}

// A window of fixed width whose height follows its contents, centered when it appears.
static bool begin_window(const char* title, bool* open, float w) {
    float s = ui_s();
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowSizeConstraints(V2(w * s, 0), V2(w * s, vp->Size.y * 0.9f), NULL, NULL);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing,
                       V2(0.5f, 0.5f));
    return igBegin(title, open,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
}

static bool browse_export_path(App* app) {
    char path[TL_PATH_MAX];
    if (s_exp.path[0]) snprintf(path, sizeof path, "%s", s_exp.path);
    else default_export_path(app, "blend", 5, path, sizeof path);
    if (!platform_file_dialog(app->window, true, FILE_KIND_BLEND, path, sizeof path)) return false;
    snprintf(s_exp.path, sizeof s_exp.path, "%s", path);
    return true;
}

static void warning_text(const char* text) {
    ui_icon(ICON_WARNING, COL32(230, 180, 60, 255));
    igSameLine(0, 4 * ui_s());
    igTextWrapped("%s", text);
}

static void import_window(App* app) {
    if (!s_imp.open) return;
    if (!begin_window(TR("Importar do Blender###import_blend"), &s_imp.open, 520)) {
        igEnd();
        return;
    }
    float s = ui_s();
    const BlendFileInfo* fi = &s_imp.info;
    igSeparatorText(TR("Arquivo"));
    igTextWrapped("%s", s_imp.path);
    if (!s_imp.info_ok) {
        warning_text(s_imp.err[0] ? s_imp.err : TR("Não foi possível ler o arquivo"));
        igSeparator();
        if (ui_button(TR("Escolher outro..."), ICON_FILE_OPEN, 0)) begin_import_blend(app);
        igSameLine(0, 6 * s);
        if (ui_button(TR("Fechar"), ICON_NONE, 0)) s_imp.open = false;
        igEnd();
        return;
    }
    igText(TR("Versão detectada: %s"), fi->label);
    if (fi->subversion) {
        igSameLine(0, 6 * s);
        igTextDisabled(TR("(subversão %d)"), fi->subversion);
    }
    igTextDisabled("%s%s", fi->compressed ? TR("Comprimido (zstd)") : TR("Sem compressão"),
                   fi->big_endian ? ", big-endian" : "");
    if (fi->note[0]) warning_text(fi->note);
    igSeparatorText(TR("Conteúdo"));
    if (fi->scene_name[0]) igText(TR("Cena: %s"), fi->scene_name);
    igTextWrapped(TR("%d objetos, %d malhas, %d materiais, %d armatures, %d actions, %d câmeras, %d luzes, %d imagens"),
                  fi->objects, fi->meshes, fi->materials, fi->armatures, fi->actions, fi->cameras, fi->lights,
                  fi->images);
    if (s_imp.done) {
        igSeparatorText(s_imp.ok ? TR("Importado") : TR("Erro"));
        igTextWrapped("%s", s_imp.result);
        igSeparator();
        if (ui_button(TR("Importar outro..."), ICON_IMPORT, 0)) begin_import_blend(app);
        igSameLine(0, 6 * s);
        if (ui_button(TR("Fechar"), ICON_NONE, 0)) s_imp.open = false;
        igEnd();
        return;
    }
    igSeparatorText(TR("Incluir"));
    igCheckbox(TR("Materiais e nodes"), &s_imp.opt.materials);
    ui_tooltip(TR("Materiais com a árvore de nodes; desligado, os objetos ficam com a cor da viewport"), -1);
    igCheckbox(TR("Animação"), &s_imp.opt.animation);
    ui_tooltip(TR("Actions, F-curves, drivers e marcadores da timeline"), -1);
    igCheckbox(TR("Armatures"), &s_imp.opt.armatures);
    ui_tooltip(TR("Ossos, restrições, modificadores Armature e grupos de vértices"), -1);
    igSeparatorText(TR("Como"));
    if (igRadioButton_Bool(TR("Juntar na cena atual"), !s_imp.as_scenes)) s_imp.as_scenes = false;
    ui_tooltip(TR("Os objetos da cena ativa do arquivo entram na cena atual"), -1);
    if (igRadioButton_Bool(TR("Como cenas novas deste arquivo"), s_imp.as_scenes)) s_imp.as_scenes = true;
    ui_tooltip(TR("Cada cena do .blend (Scene) vira uma cena deste arquivo, com as View Layers e as cópias ligadas; a cena atual fica como está"), -1);
    if (!s_imp.as_scenes) {
        igCheckbox(TR("Selecionar os objetos importados"), &s_imp.opt.select_imported);
        igTextDisabled(TR("Os objetos entram na cena atual (nomes repetidos ganham .001)."));
    } else {
        igTextDisabled(TR("%d cena(s) entram no seletor de cena (topo); nenhuma pesa enquanto não estiver à vista."), fi->scenes > 0 ? fi->scenes : 1);
    }
    // Links: the library files of the collections linked from other .blend (Blender's Find Missing Files)
    igSeparatorText(TR("Pasta das bibliotecas"));
    static char lib_dir[TL_PATH_MAX];
    igSetNextItemWidth(igGetContentRegionAvail().x - igGetFrameHeight() - 6 * s);
    igInputTextWithHint("##libdir", TR("(a pasta do arquivo e a de cima)"), lib_dir, sizeof lib_dir, 0, NULL, NULL);
    ui_tooltip(TR("Onde procurar os .blend dos objetos linkados quando não estão no caminho gravado (pelo nome do arquivo, nas subpastas também)"), -1);
    igSameLine(0, 6 * s);
    if (ui_icon_button("##libdir_pick", ICON_FILE_OPEN, false, TR("Escolher a pasta"))) {
        char path[TL_PATH_MAX];
        snprintf(path, sizeof path, "%s", lib_dir);
        if (platform_folder_dialog(app->window, TR("Pasta das bibliotecas"), path, sizeof path)) snprintf(lib_dir, sizeof lib_dir, "%s", path);
    }
    s_imp.opt.lib_dir = lib_dir[0] ? lib_dir : NULL;
    igSeparator();
    if (ui_button(TR("Importar"), ICON_IMPORT, 0)) {
        s_imp.opt.append = true;
        if (!s_imp_queued && app_defer(app, run_import_blend, NULL)) s_imp_queued = true;
        else if (!s_imp_queued) run_import_blend(app, NULL);
    }
    igSameLine(0, 6 * s);
    if (ui_button(TR("Cancelar"), ICON_NONE, 0)) s_imp.open = false;
    igEnd();
}

static void export_window(App* app) {
    if (!s_exp.open) return;
    if (!begin_window(TR("Exportar para o Blender###export_blend"), &s_exp.open, 560)) {
        igEnd();
        return;
    }
    float s = ui_s();
    int count = blend_export_target_count();
    if (s_exp.target < 0 || s_exp.target >= count) s_exp.target = blend_export_default_target();

    igSeparatorText(TR("Arquivo"));
    igSetNextItemWidth(-90 * s);
    igInputTextWithHint("##export_path", TR("Escolha onde salvar (Procurar...)"), s_exp.path, sizeof s_exp.path, 0, NULL,
                        NULL);
    igSameLine(0, 4 * s);
    if (ui_button(TR("Procurar..."), ICON_FILE_OPEN, 0)) browse_export_path(app);

    igSeparatorText(TR("Versão alvo do Blender"));
    const BlendTarget* cur = count > 0 ? blend_export_target(s_exp.target) : NULL;
    igSetNextItemWidth(220 * s);
    if (igBeginCombo("##export_target", cur ? cur->label : "-", 0)) {
        for (int i = 0; i < count; i++) {
            const BlendTarget* t = blend_export_target(i);
            if (igSelectable_Bool(t->label, i == s_exp.target, 0, V2(0, 0))) s_exp.target = i;
            if (i == blend_export_default_target()) {
                igSameLine(0, 8 * s);
                igTextDisabled(TR("(padrão)"));
            }
        }
        igEndCombo();
    }
    ui_tooltip(TR("O arquivo é escrito no formato nativo dessa versão: abra-o nela ou numa mais nova"), -1);
    if (cur && cur->notes && cur->notes[0]) warning_text(TR(cur->notes));

    igSeparatorText(TR("Incluir"));
    igCheckbox(TR("Só os objetos selecionados"), &s_exp.opt.selected_only);
    ui_tooltip(TR("Mais as armatures que os modificadores deles usam"), -1);
    igCheckbox(TR("Materiais e nodes"), &s_exp.opt.materials);
    igCheckbox(TR("Animação"), &s_exp.opt.animation);
    ui_tooltip(TR("Actions, F-curves, drivers e marcadores da timeline"), -1);
    igBeginDisabled(!s_exp.opt.animation);
    igCheckbox(TR("Fazer bake das camadas e do AnimGraph"), &s_exp.opt.bake_layers);
    ui_tooltip(TR("O Blender não tem camadas de animação nem AnimGraph: o resultado vira uma action por objeto. "
                  "Desligado, só a camada base é exportada"), -1);
    igEndDisabled();
    igCheckbox(TR("Ajustes da cena"), &s_exp.opt.scene_settings);
    ui_tooltip(TR("Render, world, intervalo de quadros e câmera ativa"), -1);
    igCheckbox(TR("Caminhos relativos"), &s_exp.opt.relative_paths);
    ui_tooltip(TR("Caminhos das imagens relativos ao .blend (//texturas/a.png)"), -1);

    if (s_exp.done) {
        const BlendExportReport* r = &s_exp.rep;
        igSeparatorText(s_exp.ok ? TR("Exportado") : TR("Erro"));
        if (s_exp.ok)
            igTextWrapped(TR("%d objetos, %d malhas, %d materiais, %d armatures (%d ossos), %d actions, %d câmeras, "
                             "%d luzes (%.1f ms)"),
                          r->objects, r->meshes, r->materials, r->armatures, r->bones, r->actions, r->cameras, r->lights,
                          r->seconds * 1000.0);
        if (r->warnings[0]) {
            if (s_exp.ok) warning_text(r->warnings);
            else igTextWrapped("%s", r->warnings);
        }
    }
    igSeparator();
    igBeginDisabled(!cur);
    if (ui_button(TR("Exportar"), ICON_EXPORT, 0) && (s_exp.path[0] || browse_export_path(app))) {
        s_exp.opt.target_version = cur->version;
        s_exp.ok = app_export_blend(app, s_exp.path, &s_exp.opt, &s_exp.rep);
        s_exp.done = true;
    }
    igEndDisabled();
    igSameLine(0, 6 * s);
    if (ui_button(s_exp.done ? TR("Fechar") : TR("Cancelar"), ICON_NONE, 0)) s_exp.open = false;
    igEnd();
}


// --- Interchange formats (io_formats.h): one import and one export window for all of them -----------------------

// Options last for the session, per format.
static struct {
    bool init[IO_FMT_COUNT];
    IoImportOptions imp[IO_FMT_COUNT];
    IoExportOptions exp[IO_FMT_COUNT];
    char imp_path[IO_FMT_COUNT][TL_PATH_MAX];
    char exp_path[IO_FMT_COUNT][TL_PATH_MAX];
    int format;          // the window's format
    bool imp_open, exp_open, done, ok;
    bool scene_range;    // export: the scene's frame range
    char result[3072];
} s_io;

static int s_io_import_format = -1; // the format whose import runs between frames

static void run_import_format(App* app, void* user) {
    (void)user;
    int id = s_io_import_format;
    s_io_import_format = -1;
    if (id < 0) return;
    s_io.ok = app_import_format(app, id, s_io.imp_path[id], &s_io.imp[id], NULL, s_io.result, sizeof s_io.result);
    s_io.done = true;
}

static void io_init(int id) {
    if (s_io.init[id]) return;
    s_io.init[id] = true;
    io_format_defaults(io_format((IoFormatId)id), &s_io.imp[id], &s_io.exp[id]);
}

static void begin_import_format(App* app, const IoFormat* f) {
    io_init(f->id);
    char path[TL_PATH_MAX];
    snprintf(path, sizeof path, "%s", s_io.imp_path[f->id]);
    if (!platform_file_dialog_ext(app->window, false, f->name, f->extensions, path, sizeof path)) return;
    snprintf(s_io.imp_path[f->id], sizeof s_io.imp_path[f->id], "%s", path);
    s_io.format = f->id;
    s_io.imp_open = true;
    s_io.exp_open = false;
    s_io.done = false;
}

static void begin_export_format(App* app, const IoFormat* f) {
    io_init(f->id);
    if (!s_io.exp_path[f->id][0])
        default_export_path(app, f->extensions, (int)strcspn(f->extensions, ";"), s_io.exp_path[f->id],
                            sizeof s_io.exp_path[f->id]);
    s_io.format = f->id;
    s_io.exp_open = true;
    s_io.imp_open = false;
    s_io.done = false;
    s_io.scene_range = s_io.exp[f->id].frame_end < s_io.exp[f->id].frame_start;
}

static void axes_fields(IoAxis* forward, IoAxis* up) {
    float s = ui_s();
    IoAxis* ax[2] = { forward, up };
    const char* labels[2] = { TR("Para frente"), TR("Para cima") };
    for (int k = 0; k < 2; k++) {
        if (k) igSameLine(0, 12 * s);
        igTextUnformatted(labels[k], NULL);
        igSameLine(0, 4 * s);
        igSetNextItemWidth(70 * s);
        char id[16];
        snprintf(id, sizeof id, "##axis%d", k);
        if (igBeginCombo(id, io_axis_name(*ax[k]), 0)) {
            for (int a = 0; a < IO_AXIS_COUNT; a++)
                if (igSelectable_Bool(io_axis_name((IoAxis)a), a == (int)*ax[k], 0, V2(0, 0))) *ax[k] = (IoAxis)a;
            igEndCombo();
        }
    }
    if (*forward % 3 == *up % 3) warning_text(TR("Para frente e Para cima não podem estar no mesmo eixo"));
}

static void variant_field(const char* const* variants, int count, int* v) {
    if (!variants || count <= 0) return;
    if (*v < 0 || *v >= count) *v = 0;
    igTextUnformatted(TR("Tipo"), NULL);
    igSameLine(0, 4 * ui_s());
    igSetNextItemWidth(220 * ui_s());
    if (igBeginCombo("##variant", TR(variants[*v]), 0)) {
        for (int i = 0; i < count; i++)
            if (igSelectable_Bool(TR(variants[i]), i == *v, 0, V2(0, 0))) *v = i;
        igEndCombo();
    }
}

static void scale_field(float* scale) {
    igSetNextItemWidth(160 * ui_s());
    igDragFloat(TR("Escala"), scale, 0.01f, 0.0001f, 10000.0f, "%.4g", ImGuiSliderFlags_AlwaysClamp);
}

static void result_section(void) {
    if (!s_io.done) return;
    igSeparatorText(s_io.ok ? TR("Concluído") : TR("Erro"));
    igTextWrapped("%s", s_io.result);
}

static void import_format_window(App* app) {
    if (!s_io.imp_open) return;
    const IoFormat* f = io_format((IoFormatId)s_io.format);
    char title[160];
    snprintf(title, sizeof title, "%s: %s###import_format", TR("Importar"), f->name);
    if (!begin_window(title, &s_io.imp_open, 520)) {
        igEnd();
        return;
    }
    float s = ui_s();
    IoImportOptions* o = &s_io.imp[f->id];
    uint32_t m = f->import_opts;
    igSeparatorText(TR("Arquivo"));
    igTextWrapped("%s", s_io.imp_path[f->id]);
    if (m & IO_OPT_VARIANT) variant_field(f->import_variants, f->import_variant_count, &o->variant);
    if (m & (IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_FILE_AXES)) igSeparatorText(TR("Transformação"));
    if (m & IO_OPT_SCALE) scale_field(&o->scale);
    if (m & IO_OPT_FILE_AXES) {
        igCheckbox(TR("Usar os eixos e a unidade do arquivo"), &o->use_file_axes);
        ui_tooltip(TR("O arquivo diz qual eixo é para cima e a unidade de medida; desligado, valem os eixos abaixo"), -1);
    }
    if (m & IO_OPT_AXES) {
        igBeginDisabled((m & IO_OPT_FILE_AXES) && o->use_file_axes);
        axes_fields(&o->forward, &o->up);
        igEndDisabled();
    }
    igSeparatorText(TR("Incluir"));
    if (m & IO_OPT_MATERIALS) igCheckbox(TR("Materiais e texturas"), &o->materials);
    if (m & IO_OPT_ARMATURES) igCheckbox(TR("Armatures e pesos"), &o->armatures);
    if (m & IO_OPT_END_BONES) {
        igCheckbox(TR("Manter as pontas \"_end\" como ossos escondidos"), &o->keep_end_bones);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Os FBX do RGB MoCap terminam cada cadeia num osso \"<osso>_end\" que só marca a ponta. Desligado: "
                                  "a ponta vira o fim do osso de cima e não sobra osso a mais."));
    }
    if (m & IO_OPT_ANIMATION) igCheckbox(TR("Animação"), &o->animation);
    if (m & IO_OPT_CAMERAS) igCheckbox(TR("Câmeras"), &o->cameras);
    if (m & IO_OPT_LIGHTS) igCheckbox(TR("Luzes"), &o->lights);
    if (m & IO_OPT_NORMALS) {
        igCheckbox(TR("Suavizar pelas normais do arquivo"), &o->smooth_from_normals);
        ui_tooltip(TR("Objetos com normais suaves no arquivo ficam com sombreamento suave"), -1);
    }
    if (m & IO_OPT_MERGE_VERTS) {
        igCheckbox(TR("Juntar vértices repetidos"), &o->merge_vertices);
        ui_tooltip(TR("Une os vértices que o arquivo separa só por guardar dados por vértice"), -1);
    }
    igCheckbox(TR("Selecionar os objetos importados"), &o->select_imported);
    igTextDisabled(TR("Os objetos entram na cena atual (nomes repetidos ganham .001)."));
    result_section();
    igSeparator();
    if (s_io.done) {
        if (ui_button(TR("Importar outro..."), ICON_IMPORT, 0)) begin_import_format(app, f);
    } else if (ui_button(TR("Importar"), ICON_IMPORT, 0)) {
        s_io_import_format = f->id;
        if (!app_defer(app, run_import_format, NULL)) run_import_format(app, NULL);
    }
    igSameLine(0, 6 * s);
    if (ui_button(s_io.done ? TR("Fechar") : TR("Cancelar"), ICON_NONE, 0)) s_io.imp_open = false;
    igEnd();
}

static bool browse_format_path(App* app, const IoFormat* f) {
    char path[TL_PATH_MAX];
    snprintf(path, sizeof path, "%s", s_io.exp_path[f->id]);
    if (!platform_file_dialog_ext(app->window, true, f->name, f->extensions, path, sizeof path)) return false;
    snprintf(s_io.exp_path[f->id], sizeof s_io.exp_path[f->id], "%s", path);
    return true;
}

static void frame_range_fields(App* app, IoExportOptions* o) {
    float s = ui_s();
    if (igCheckbox(TR("Intervalo da cena"), &s_io.scene_range) && !s_io.scene_range) {
        o->frame_start = app->scene.frame_start;
        o->frame_end = app->scene.frame_end;
    }
    if (s_io.scene_range) o->frame_end = o->frame_start - 1;
    // With the scene's range the fields show it (the options keep end < start, which means "the scene's")
    int shown[2] = { app->scene.frame_start, app->scene.frame_end };
    int* start = s_io.scene_range ? &shown[0] : &o->frame_start;
    int* end = s_io.scene_range ? &shown[1] : &o->frame_end;
    igBeginDisabled(s_io.scene_range);
    igSetNextItemWidth(90 * s);
    igDragInt(TR("Início"), start, 1.0f, -100000, 100000, "%d", 0);
    igSameLine(0, 10 * s);
    igSetNextItemWidth(90 * s);
    igDragInt(TR("Fim"), end, 1.0f, -100000, 100000, "%d", 0);
    igEndDisabled();
    igSameLine(0, 10 * s);
    igSetNextItemWidth(70 * s);
    igDragInt(TR("Passo de quadros"), &o->frame_step, 0.1f, 1, 1000, "%d", ImGuiSliderFlags_AlwaysClamp);
}

static void path_mode_field(IoExportOptions* o) {
    float s = ui_s();
    igTextUnformatted(TR("Caminhos das imagens"), NULL);
    igSameLine(0, 4 * s);
    igSetNextItemWidth(160 * s);
    if (o->path_mode < 0 || o->path_mode >= IO_PATH_COUNT) o->path_mode = IO_PATH_AUTO;
    if (igBeginCombo("##path_mode", TR(io_path_mode_name((IoPathMode)o->path_mode)), 0)) {
        for (int i = 0; i < IO_PATH_COUNT; i++)
            if (igSelectable_Bool(TR(io_path_mode_name((IoPathMode)i)), i == o->path_mode, 0, V2(0, 0))) o->path_mode = i;
        igEndCombo();
    }
    ui_tooltip(TR("Auto: relativo quando a imagem está na pasta do arquivo. Copiar: copia as imagens para junto "
                  "do arquivo. Embutir: dentro do arquivo, quando o formato permite"), -1);
}

static void export_format_window(App* app) {
    if (!s_io.exp_open) return;
    const IoFormat* f = io_format((IoFormatId)s_io.format);
    char title[160];
    snprintf(title, sizeof title, "%s: %s###export_format", TR("Exportar"), f->name);
    if (!begin_window(title, &s_io.exp_open, 560)) {
        igEnd();
        return;
    }
    float s = ui_s();
    IoExportOptions* o = &s_io.exp[f->id];
    uint32_t m = f->export_opts;
    igSeparatorText(TR("Arquivo"));
    igSetNextItemWidth(-90 * s);
    igInputTextWithHint("##export_format_path", TR("Escolha onde salvar (Procurar...)"), s_io.exp_path[f->id],
                        sizeof s_io.exp_path[f->id], 0, NULL, NULL);
    igSameLine(0, 4 * s);
    if (ui_button(TR("Procurar..."), ICON_FILE_OPEN, 0)) browse_format_path(app, f);
    if (m & IO_OPT_VARIANT) variant_field(f->export_variants, f->export_variant_count, &o->variant);
    if ((m & IO_OPT_USD_LAYER) && app->scene.usd_link) { // P6: the stage the scene came from, edited in layers
        igCheckbox(TR("Só as edições, numa camada sobre o arquivo de origem"), &o->usd_edit_layer);
        ui_tooltip(TR("Grava só o que mudou desde a importação (objetos movidos, ocultos, apagados, materiais) numa camada "
                      "nova cujos subLayers apontam para o arquivo USD de origem, que não é regravado. Objetos novos vão "
                      "para uma camada própria"),
                   -1);
        if (o->usd_edit_layer) {
            UsdEditCounts c;
            usd_link_count_edits(&app->scene, &c);
            igTextDisabled(TR("Origem: %s"), app->scene.usd_link->root);
            igTextDisabled(TR("%d movidos, %d ocultos, %d apagados, %d com outro material, %d materiais editados, %d novos"),
                           c.moved, c.hidden, c.deleted, c.rebound, c.materials, c.added);
        }
    } else o->usd_edit_layer = false;
    if (m & IO_OPT_MATERIALX) {
        igCheckbox(TR("MaterialX (além do UsdPreviewSurface)"), &o->materialx);
        ui_tooltip(TR("Cada material leva também a rede MaterialX (outputs:mtlx:surface), que o Hydra, o Houdini e o "
                      "Omniverse leem"),
                   -1);
        if (o->materialx) {
            igSameLine(0, 6 * s);
            igSetNextItemWidth(130 * s);
            if (igBeginCombo("##mtlx_model_exp", TR(mtlx_model_name((MtlxModel)o->materialx_model)), 0)) {
                for (int i = 0; i < MTLX_MODEL_COUNT; i++)
                    if (mtlx_model_available((MtlxModel)i) && igSelectable_Bool(TR(mtlx_model_name((MtlxModel)i)), i == o->materialx_model, 0, V2(0, 0)))
                        o->materialx_model = i;
                igEndCombo();
            }
        }
    }

    igSeparatorText(TR("Incluir"));
    if (m & IO_OPT_SELECTED_ONLY) igCheckbox(TR("Só os objetos selecionados"), &o->selected_only);
    if (m & IO_OPT_VISIBLE_ONLY) igCheckbox(TR("Só os objetos visíveis"), &o->visible_only);
    if (m & IO_OPT_MATERIALS) igCheckbox(TR("Materiais e texturas"), &o->materials);
    if (m & IO_OPT_ARMATURES) igCheckbox(TR("Armatures e pesos"), &o->armatures);
    if (m & IO_OPT_CAMERAS) igCheckbox(TR("Câmeras"), &o->cameras);
    if (m & IO_OPT_LIGHTS) igCheckbox(TR("Luzes"), &o->lights);
    if (m & (IO_OPT_NORMALS | IO_OPT_UVS | IO_OPT_TRIANGULATE | IO_OPT_APPLY_DEFORM)) igSeparatorText(TR("Geometria"));
    if (m & IO_OPT_APPLY_DEFORM) {
        igCheckbox(TR("Aplicar modificadores"), &o->apply_modifiers);
        ui_tooltip(TR("Grava cada malha com a sua pilha de modificadores (como o Blender); uma malha com Armature gravada "
                      "com pesos fica em repouso"),
                   -1);
        igCheckbox(TR("Aplicar a deformação das armatures"), &o->apply_deform);
        ui_tooltip(TR("Grava a malha deformada pela pose; desligado, a malha em repouso com os pesos"), -1);
    }
    if (m & IO_OPT_NORMALS) igCheckbox(TR("Normais"), &o->normals);
    if (m & IO_OPT_UVS) igCheckbox(TR("UVs"), &o->uvs);
    if (m & IO_OPT_TRIANGULATE) igCheckbox(TR("Triangular"), &o->triangulate);
    if (m & (IO_OPT_SCALE | IO_OPT_AXES)) igSeparatorText(TR("Transformação"));
    if (m & IO_OPT_SCALE) scale_field(&o->scale);
    if (m & IO_OPT_AXES) axes_fields(&o->forward, &o->up);
    if (m & (IO_OPT_ANIMATION | IO_OPT_FRAME_RANGE)) igSeparatorText(TR("Animação"));
    if (m & IO_OPT_ANIMATION) igCheckbox(TR("Animação"), &o->animation);
    if (m & IO_OPT_BAKE) {
        igBeginDisabled(!o->animation);
        igCheckbox(TR("Fazer bake (uma key por quadro)"), &o->bake);
        ui_tooltip(TR("Camadas, AnimGraph, restrições e drivers viram keys em cada quadro do intervalo"), -1);
        igEndDisabled();
    }
    if (m & IO_OPT_FRAME_RANGE) frame_range_fields(app, o);
    if (m & IO_OPT_PATH_MODE) {
        igSeparatorText(TR("Texturas"));
        path_mode_field(o);
    }
    result_section();
    igSeparator();
    if (ui_button(TR("Exportar"), ICON_EXPORT, 0) && (s_io.exp_path[f->id][0] || browse_format_path(app, f))) {
        s_io.ok = app_export_format(app, f->id, s_io.exp_path[f->id], o, NULL, s_io.result, sizeof s_io.result);
        s_io.done = true;
    }
    igSameLine(0, 6 * s);
    if (ui_button(s_io.done ? TR("Fechar") : TR("Cancelar"), ICON_NONE, 0)) s_io.exp_open = false;
    igEnd();
}
void ui_file_io_windows(App* app) {
    import_window(app);
    export_window(app);
    import_format_window(app);
    export_format_window(app);
}
