// Preferences > AI > Mocap (plan RG3, mocap_manager.h): the RGB MoCap installation the mocap engine uses (found by itself
// when the preference is empty), the engine folder and its state, "Montar/atualizar", the model manager (the files of each
// motion model, ready or not, "Baixar" / "Importar arquivo..." with the provider's instructions, a progress bar and
// "Cancelar") and "Instalar motor" for who has no RGB MoCap. PC only (the engine runs Python with PyTorch and CUDA).
#include <stdio.h>
#include <string.h>

#include "crashlog.h"
#include "mocap_manager.h"
#include "platform.h"
#include "ui.h"
#include "updater.h"

#ifndef __ANDROID__
static MocapManager s_mm;
static bool s_searched;         // the installation was looked for once this session
static bool s_started;          // the first refresh ran
static char s_install_dir[512]; // "Instalar motor": the folder
static char s_queue[64][48];    // "Baixar o que falta": the files after the running one
static int s_queue_n;
static char s_err[512];         // what a button could not start

static const ImVec4 COL_OK = { 0.45f, 0.85f, 0.45f, 1.0f };
static const ImVec4 COL_WARN = { 0.95f, 0.75f, 0.35f, 1.0f };
static const ImVec4 COL_BAD = { 0.95f, 0.45f, 0.40f, 1.0f };

static void fmt_bytes(double b, char* out, size_t cap) {
    if (b >= 1024.0 * 1024.0 * 1024.0) snprintf(out, cap, "%.2f GiB", b / (1024.0 * 1024.0 * 1024.0));
    else if (b >= 1024.0 * 1024.0) snprintf(out, cap, "%.1f MiB", b / (1024.0 * 1024.0));
    else if (b >= 1024.0) snprintf(out, cap, "%.0f KiB", b / 1024.0);
    else snprintf(out, cap, "%.0f B", b);
}

static void refresh(App* app, bool mount) {
    Prefs* p = &app->prefs;
    mocap_manager_refresh(&s_mm, p->mocap_source_dir, p->mocap_home_dir, mount);
}

static void queue_next(void) {
    while (s_queue_n > 0) {
        char key[48];
        snprintf(key, sizeof key, "%s", s_queue[0]);
        memmove(s_queue, s_queue + 1, (size_t)(s_queue_n - 1) * sizeof s_queue[0]);
        s_queue_n--;
        int i = mocap_catalog_find(&s_mm.now.cat, key);
        if (i >= 0 && s_mm.now.cat.models[i].ready) continue;
        if (mocap_manager_download(&s_mm, key, s_err, sizeof s_err)) return;
    }
}

static void queue_add(const char* key) {
    for (int i = 0; i < s_queue_n; i++)
        if (!strcmp(s_queue[i], key)) return;
    if (s_queue_n < 64) snprintf(s_queue[s_queue_n++], sizeof s_queue[0], "%s", key);
}

// The installation: found by itself once when the preference is empty (the old flowhmr_dir first)
static void find_source(App* app) {
    Prefs* p = &app->prefs;
    s_searched = true;
    if (p->mocap_source_dir[0]) return;
    char found[1024];
    if (mocap_manager_find_source(p->flowhmr_dir, found, sizeof found)) {
        snprintf(p->mocap_source_dir, sizeof p->mocap_source_dir, "%s", found);
        app_prefs_changed(app);
    }
}

static void section_folders(App* app) {
    Prefs* p = &app->prefs;
    float s = ui_s();
    bool busy = mocap_manager_refreshing(&s_mm) || mocap_manager_job_running(&s_mm);
    ui_prop_label(TR("Instalação do RGB MoCap"));
    igSetNextItemWidth(-170 * s);
    if (igInputTextWithHint("##mocap_source", TR("(a pasta do RGB MoCap: runtime, models, worker_boot.py)"), p->mocap_source_dir,
                            sizeof p->mocap_source_dir, 0, NULL, NULL))
        app_prefs_changed(app);
    if (igIsItemDeactivatedAfterEdit()) refresh(app, false);
    igSameLine(0, 6 * s);
    if (ui_button(TR("Escolher...##mocap_source"), ICON_NONE, 0)) {
        char path[512];
        snprintf(path, sizeof path, "%s", p->mocap_source_dir);
        if (platform_folder_dialog(app->window, TR("A instalação do RGB MoCap"), path, sizeof path)) {
            size_t l = strlen(path);
            while (l > 3 && (path[l - 1] == '\\' || path[l - 1] == '/')) path[--l] = 0;
            snprintf(p->mocap_source_dir, sizeof p->mocap_source_dir, "%s", path);
            app_prefs_changed(app);
            refresh(app, false);
        }
    }
    igSameLine(0, 6 * s);
    if (ui_button(TR("Procurar"), ICON_NONE, 0)) {
        char found[1024];
        if (mocap_manager_find_source(p->flowhmr_dir, found, sizeof found)) {
            snprintf(p->mocap_source_dir, sizeof p->mocap_source_dir, "%s", found);
            app_prefs_changed(app);
            refresh(app, false);
        } else app_set_status(app, "%s", TR("Nenhuma instalação do RGB MoCap encontrada."));
    }
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Procura na pasta antiga do FlowHMR e em <disco>:\\toyxyz_RGBMocap e <disco>:\\Mocap\\toyxyz_RGBMocap de cada "
                              "disco."));

    char def_home[1024];
    mocap_engine_default_home(p->mocap_source_dir, def_home, sizeof def_home);
    ui_prop_label(TR("Pasta do motor"));
    igSetNextItemWidth(-170 * s);
    if (igInputTextWithHint("##mocap_home", def_home, p->mocap_home_dir, sizeof p->mocap_home_dir, 0, NULL, NULL)) app_prefs_changed(app);
    if (igIsItemDeactivatedAfterEdit()) refresh(app, false);
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Onde o Tlender junta o código do motor (que vem com ele) com os runtimes e os modelos da instalação, "
                              "por junções e hardlinks: nada da instalação é mudado nem copiado. Os projetos e caches do mocap "
                              "ficam aqui. Vazio: ao lado da instalação (Tlender-Motor)."));
    igSameLine(0, 6 * s);
    if (ui_button(TR("Escolher...##mocap_home"), ICON_NONE, 0)) {
        char path[512];
        snprintf(path, sizeof path, "%s", p->mocap_home_dir[0] ? p->mocap_home_dir : def_home);
        if (platform_folder_dialog(app->window, TR("A pasta do motor de mocap"), path, sizeof path)) {
            size_t l = strlen(path);
            while (l > 3 && (path[l - 1] == '\\' || path[l - 1] == '/')) path[--l] = 0;
            snprintf(p->mocap_home_dir, sizeof p->mocap_home_dir, "%s", path);
            app_prefs_changed(app);
            refresh(app, false);
        }
    }
    igSameLine(0, 6 * s);
    if (ui_button(TR("Abrir##mocap_home"), ICON_NONE, 0)) crash_open_folder(p->mocap_home_dir[0] ? p->mocap_home_dir : def_home, NULL);

    ui_prop_label(TR("Estado"));
    const MocapRefresh* r = &s_mm.now;
    if (mocap_manager_refreshing(&s_mm)) igTextDisabled("%s", s_mm.mount ? TR("Montando e conferindo o motor...") : TR("Conferindo o motor..."));
    else if (!s_mm.refreshed) igTextDisabled("%s", "...");
    else if (!r->opened) igTextColored(r->mounted ? COL_BAD : COL_WARN, "%s", r->open_err);
    else if (!r->checked) igTextColored(COL_BAD, TR("Os runtimes não batem com este Tlender: %s"), r->check_err);
    else igTextColored(COL_OK, TR("Pronto: montado e conferido (%d de %d arquivos de modelo prontos)"), r->cat.ready, r->cat.model_count);
    if (s_mm.refreshed && r->opened && r->info_err[0]) igTextColored(COL_WARN, TR("A lista de modelos falhou: %s"), r->info_err);
    ui_prop_label("");
    igBeginDisabled(busy || !mocap_engine_is_install(p->mocap_source_dir));
    if (ui_button(TR("Montar/atualizar"), ICON_NONE, 0)) refresh(app, true);
    igEndDisabled();
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        igSetTooltip("%s", TR("Monta a pasta do motor (a primeira vez copia ~2600 arquivos do código, segundos) ou a põe em dia com "
                              "o código desta versão do Tlender, confere os runtimes e relê a lista de modelos."));
}

static void job_row(void);

static void section_install(App* app) {
    Prefs* p = &app->prefs;
    float s = ui_s();
    bool have = mocap_engine_is_install(p->mocap_source_dir);
    if (!igTreeNodeEx_Str(TR("Instalar motor (para quem não tem o RGB MoCap)"), ImGuiTreeNodeFlags_SpanAvailWidth | (have ? 0 : ImGuiTreeNodeFlags_DefaultOpen)))
        return;
    igTextWrapped("%s", TR("Instala o RGB MoCap (MIT) a partir do código que vem com o Tlender, numa pasta nova que vira a instalação "
                           "acima. É o instalador dele: o uv, um Python privado, os runtimes com PyTorch e CUDA (só placas NVIDIA) "
                           "conferidos pelo SHA-256, o FFmpeg e o Blender 4.5 que ele exige. Os modelos vêm depois, pela lista abaixo."));
    if (!s_install_dir[0]) mocap_manager_default_install_dir(s_install_dir, sizeof s_install_dir);
    ui_prop_label(TR("Pasta"));
    igSetNextItemWidth(-90 * s);
    igInputText("##mocap_install_dir", s_install_dir, sizeof s_install_dir, 0, NULL, NULL);
    igSameLine(0, 6 * s);
    if (ui_button(TR("Escolher...##mocap_install"), ICON_NONE, 0)) {
        char path[512];
        snprintf(path, sizeof path, "%s", s_install_dir);
        if (platform_folder_dialog(app->window, TR("Onde instalar o motor de mocap"), path, sizeof path)) {
            size_t l = strlen(path);
            while (l > 3 && (path[l - 1] == '\\' || path[l - 1] == '/')) path[--l] = 0;
            snprintf(s_install_dir, sizeof s_install_dir, "%s", path);
        }
    }
    int64_t need = mocap_manager_install_bytes(), free_b = mocap_manager_free_bytes(s_install_dir);
    char a[32], b[32];
    fmt_bytes((double)need, a, sizeof a);
    fmt_bytes((double)free_b, b, sizeof b);
    ui_prop_label(TR("Espaço"));
    if (free_b < 0) igTextDisabled(TR("Precisa de %s livres"), a);
    else igTextColored(free_b >= need ? COL_OK : COL_BAD, TR("Precisa de %s livres; o disco tem %s"), a, b);
    ui_prop_label("");
    igBeginDisabled(mocap_manager_job_running(&s_mm));
    if (ui_button(TR("Instalar motor"), ICON_NONE, 0) && !mocap_manager_install(&s_mm, s_install_dir, s_err, sizeof s_err))
        app_set_status(app, "%s", s_err);
    igEndDisabled();
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        igSetTooltip("%s", TR("Baixa ~12 GB e leva de 20 minutos a mais de uma hora. Pode cancelar: rodar de novo na mesma pasta continua "
                              "de onde parou."));
    if (s_mm.job_kind == MJOB_INSTALL || s_mm.last_kind == MJOB_INSTALL) job_row(); // progress and the installer's log here
    igTreePop();
}

static void job_row(void) {
    float s = ui_s();
    if (mocap_manager_job_running(&s_mm)) {
        double t = tl_time_seconds() - s_mm.job_t0;
        char lbl[256], cur[32], tot[32];
        float frac = s_mm.job_total > 0 ? (float)(s_mm.job_current / s_mm.job_total) : -1.0f * (float)t;
        if (s_mm.job_total > 1024) {
            fmt_bytes(s_mm.job_current, cur, sizeof cur);
            fmt_bytes(s_mm.job_total, tot, sizeof tot);
            snprintf(lbl, sizeof lbl, "%s / %s", cur, tot);
        } else if (s_mm.job_total > 0) snprintf(lbl, sizeof lbl, "%.0f / %.0f", s_mm.job_current, s_mm.job_total);
        else snprintf(lbl, sizeof lbl, "%.0f s", t);
        const char* what = s_mm.job_kind == MJOB_DOWNLOAD ? TR("Baixando") : s_mm.job_kind == MJOB_IMPORT ? TR("Importando") : TR("Instalando");
        igText("%s %s", what, s_mm.job_label);
        igProgressBar(frac, V2(-90 * s, 0), lbl);
        igSameLine(0, 6 * s);
        if (ui_button(TR("Cancelar##mocap_job"), ICON_NONE, 0)) {
            s_queue_n = 0;
            mocap_manager_cancel(&s_mm);
        }
        // the worker's own "Downloading <name>" repeats the title: only what says more (the installer's steps)
        if (s_mm.job_message[0] && strncmp(s_mm.job_message, "Downloading ", 12)) igTextDisabled("%s", s_mm.job_message);
        if (s_queue_n) igTextDisabled(TR("Depois: mais %d arquivo(s)"), s_queue_n);
    } else if (s_mm.last_kind != MJOB_NONE && s_mm.last_message[0])
        igTextColored(s_mm.last_ok ? COL_OK : s_mm.last_cancelled ? COL_WARN : COL_BAD, "%s", s_mm.last_message);
    if (s_err[0]) igTextColored(COL_BAD, "%s", s_err);
    if ((s_mm.job_kind == MJOB_INSTALL || s_mm.last_kind == MJOB_INSTALL) && s_mm.log[0] &&
        igTreeNode_Str(TR("Registro do instalador"))) {
        if (igBeginChild_Str("##mocap_install_log", V2(0, 160 * s), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
            igTextUnformatted(s_mm.log, NULL);
            if (mocap_manager_job_running(&s_mm)) igSetScrollHereY(1.0f);
        }
        igEndChild();
        igTreePop();
    }
}

static void model_row(App* app, const MocapCatModel* m, int gi) {
    float s = ui_s();
    igTableNextRow(0, 0);
    igPushID_Str(m->key);
    igPushID_Int(gi);
    igTableNextColumn();
    igTextUnformatted(m->name, NULL);
    if (igIsItemHovered(0))
        igSetTooltip(TR("%s\nArquivo: models/%s\nEtapas que usam: %s%s%s"), m->key, m->relative, m->stages[0] ? m->stages : "-",
                     m->sha256[0] ? "\nSHA-256: " : "", m->sha256);
    igTableNextColumn();
    char b[32];
    fmt_bytes(m->ready ? m->bytes : m->minimum_bytes, b, sizeof b);
    if (m->ready) igTextUnformatted(b, NULL);
    else igTextDisabled("~%s", b);
    igTableNextColumn();
    if (m->ready) igTextColored(COL_OK, "%s", TR("Pronto"));
    else igTextColored(COL_WARN, "%s", m->downloadable ? TR("Falta") : TR("Pede cadastro"));
    igTableNextColumn();
    bool busy = mocap_manager_job_running(&s_mm) || mocap_manager_refreshing(&s_mm) || !s_mm.now.opened;
    igBeginDisabled(busy);
    if (!m->ready && m->downloadable && igSmallButton(TR("Baixar"))) {
        s_err[0] = 0;
        mocap_manager_download(&s_mm, m->key, s_err, sizeof s_err);
    }
    if (!m->ready && m->downloadable) igSameLine(0, 4 * s);
    if (m->importable && !m->ready && igSmallButton(TR("Importar arquivo..."))) {
        char path[1024] = "";
        const char* dot = strrchr(m->relative, '.');
        const char* slash = strrchr(m->relative, '/');
        snprintf(path, sizeof path, "%s", slash ? slash + 1 : m->relative);
        if (platform_file_dialog_ext(app->window, false, m->name, dot ? dot + 1 : "*", path, sizeof path)) {
            s_err[0] = 0;
            mocap_manager_import(&s_mm, m->key, path, s_err, sizeof s_err);
        }
    }
    igEndDisabled();
    if (!m->ready && m->instructions && m->instructions[0]) {
        igSameLine(0, 4 * s);
        if (igSmallButton(TR("Como obter"))) igOpenPopup_Str("##howto", 0);
        if (igBeginPopup("##howto", 0)) {
            igPushTextWrapPos(560 * s);
            igTextUnformatted(m->name, NULL);
            igSeparator();
            igTextUnformatted(m->instructions, NULL);
            igSpacing();
            const char* base = strrchr(m->relative, '/');
            igTextDisabled(TR("Depois: \"Importar arquivo...\" nesta linha e escolha o arquivo baixado (%s)."), base ? base + 1 : m->relative);
            igPopTextWrapPos();
            if (m->page[0] && ui_button(TR("Abrir página de download"), ICON_NONE, 0)) update_open_url(m->page);
            if (m->url[0] && strcmp(m->url, m->page)) {
                igSameLine(0, 6 * s);
                if (ui_button(TR("Página do projeto"), ICON_NONE, 0)) update_open_url(m->url);
            }
            igEndPopup();
        }
    } else if (!m->ready && !m->downloadable && m->page[0]) {
        igSameLine(0, 4 * s);
        if (igSmallButton(TR("Página"))) update_open_url(m->page);
    }
    igPopID();
    igPopID();
}

static void section_models(App* app) {
    Prefs* p = &app->prefs;
    float s = ui_s();
    const MocapCatalog* c = &s_mm.now.cat;
    char home[1024];
    if (p->mocap_home_dir[0]) snprintf(home, sizeof home, "%s", p->mocap_home_dir);
    else mocap_engine_default_home(p->mocap_source_dir, home, sizeof home);
    igSeparatorText(TR("Modelos"));
    igTextWrapped(TR("Os modelos ficam em %s\\models, uma junção para a pasta models da instalação (%s): são os mesmos do app do RGB "
                     "MoCap, e o que for baixado aqui também serve para ele. Cada arquivo é conferido pelo SHA-256."),
                  home, p->mocap_source_dir[0] ? p->mocap_source_dir : "?");
    if (ui_button(TR("Abrir pasta dos modelos"), ICON_NONE, 0)) {
        char dir[1100];
        snprintf(dir, sizeof dir, "%s\\models", home);
        crash_open_folder(dir, NULL);
    }
    igSameLine(0, 6 * s);
    igBeginDisabled(mocap_manager_refreshing(&s_mm) || !s_mm.now.opened);
    if (ui_button(TR("Atualizar lista"), ICON_NONE, 0)) refresh(app, false);
    igEndDisabled();
    if (s_mm.job_kind != MJOB_INSTALL && s_mm.last_kind != MJOB_INSTALL) job_row();
    if (!c->model_count) {
        if (s_mm.refreshed && !mocap_manager_refreshing(&s_mm)) igTextDisabled("%s", TR("A lista aparece quando o motor estiver montado."));
        return;
    }
    for (int gi = 0; gi < c->group_count; gi++) {
        const MocapCatGroup* g = &c->groups[gi];
        char head[256], have[32], miss[32];
        fmt_bytes(g->bytes_ready, have, sizeof have);
        fmt_bytes(g->bytes_missing, miss, sizeof miss);
        const char* label = g->key[0] ? g->label : TR("Outros");
        if (g->ready == g->count) snprintf(head, sizeof head, TR("%s: %d/%d prontos (%s)###grp_%s"), label, g->ready, g->count, have, g->key);
        else snprintf(head, sizeof head, TR("%s: %d/%d prontos, falta ~%s###grp_%s"), label, g->ready, g->count, miss, g->key);
        igPushStyleColor_Vec4(ImGuiCol_Text, g->ready == g->count ? COL_OK : igGetStyle()->Colors[ImGuiCol_Text]);
        bool open = igTreeNodeEx_Str(head, ImGuiTreeNodeFlags_SpanAvailWidth | (!strcmp(g->key, "exmr") ? ImGuiTreeNodeFlags_DefaultOpen : 0));
        igPopStyleColor(1);
        if (!open) continue;
        igPushID_Int(gi);
        if (!g->runtime) {
            const char* setup = !strcmp(g->key, "mamma") ? "Setup_MAMMA.cmd" : !strcmp(g->key, "prompthmr") ? "Setup_PromptHMR.cmd"
                              : !strcmp(g->key, "gemx") ? "Setup_GEMX.cmd" : "install.cmd";
            igTextColored(COL_WARN, TR("O runtime de %s não está instalado: rode o %s da instalação do RGB MoCap."), label, setup);
        }
        int missing = 0;
        for (int i = 0; i < g->count; i++) {
            const MocapCatModel* m = &c->models[g->models[i]];
            if (!m->ready && m->downloadable) missing++;
        }
        igBeginDisabled(mocap_manager_job_running(&s_mm) || mocap_manager_refreshing(&s_mm));
        char all[96];
        snprintf(all, sizeof all, TR("Baixar o que falta (%d)"), missing);
        if (missing && ui_button(all, ICON_NONE, 0)) {
            s_err[0] = 0;
            for (int i = 0; i < g->count; i++) {
                const MocapCatModel* m = &c->models[g->models[i]];
                if (!m->ready && m->downloadable) queue_add(m->key);
            }
            queue_next();
        }
        igEndDisabled();
        if (igBeginTable("##models", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp, V2(0, 0), 0.0f)) {
            igTableSetupColumn(TR("Arquivo"), 0, 2.4f, 0);
            igTableSetupColumn(TR("Tamanho"), 0, 0.75f, 0);
            igTableSetupColumn(TR("Estado"), 0, 0.85f, 0);
            igTableSetupColumn("", 0, 3.0f, 0);
            igTableHeadersRow();
            for (int i = 0; i < g->count; i++) model_row(app, &c->models[g->models[i]], gi);
            igEndTable();
        }
        igPopID();
        igTreePop();
    }
}

void ui_prefs_mocap_section(App* app) {
    Prefs* p = &app->prefs;
    if (!s_searched) find_source(app);
    if (!s_started) {
        s_started = true;
        refresh(app, false); // reads an already mounted home; "Montar/atualizar" mounts
    }
    if (mocap_manager_poll(&s_mm)) {
        if (s_mm.last_kind == MJOB_INSTALL && s_mm.last_ok && !mocap_manager_job_running(&s_mm)) {
            // the new installation is the source
            snprintf(p->mocap_source_dir, sizeof p->mocap_source_dir, "%s", s_install_dir);
            app_prefs_changed(app);
            s_mm.last_kind = MJOB_NONE;
            refresh(app, true);
        } else if (!mocap_manager_job_running(&s_mm) && s_queue_n) {
            if (s_mm.last_ok || s_mm.last_kind == MJOB_NONE) queue_next();
            else s_queue_n = 0; // a download failed or was cancelled: the rest waits for the user
        }
    }
    if (!ui_panel_begin("mocap_engine", TR("Mocap (RGB MoCap)"), true, NULL)) {
        ui_panel_end();
        return;
    }
    igTextWrapped("%s", TR("O mocap por vídeo do PC roda o motor do RGB MoCap (MIT): o código vem com o Tlender; os runtimes Python (~12 GB) "
                           "e os modelos (~29 GB) vêm de uma instalação do RGB MoCap neste computador. Placa NVIDIA com CUDA."));
    igSpacing();
    section_folders(app);
    igSpacing();
    section_install(app);
    igSpacing();
    section_models(app);
    ui_panel_end();
}
#else
void ui_prefs_mocap_section(App* app) { (void)app; }
#endif
