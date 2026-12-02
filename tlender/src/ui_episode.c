// The episode panel (plan item I49; episode.h): a window that lists an episode's scenes of the series (state, layout,
// preview, the latest animation version and its playblast) from the series' folders, which are only read. The notes
// about a scene are kept in the program's settings folder. Opened from Window > Episódio.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "episode.h"
#include "i18n.h"
#include "icons.h"
#include "platform.h"
#include "platform_files.h"
#include "prefs.h"
#include "ui.h"

bool app_open_external(const char* path_utf8); // app_shots_launch.c: the file in the system's own program

static struct {
    bool open, loaded_settings, scanned;
    char root[1024];
    int year, number;
    int years[64], year_count;
    int numbers[256], number_count;
    Episode ep;
    char err[200];
    int note_shot;       // the scene whose note is in the box (-1: none)
    char note[2048];
    bool note_dirty;
} g_ep = { .note_shot = -1 };

static bool notes_dir(char* out, size_t cap) {
    char dir[1024];
    if (!prefs_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/episodios", dir);
    return true;
}

// Where the series is: remembered in the program's settings folder
static void settings_load(void) {
    g_ep.loaded_settings = true;
    g_ep.root[0] = '\0'; // none until the user picks it (then kept in serie.txt)
    char dir[1100], path[1200];
    if (!notes_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/serie.txt", dir);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return;
    char line[1100];
    if (fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (l) snprintf(g_ep.root, sizeof g_ep.root, "%s", line);
    }
    if (fgets(line, sizeof line, f)) sscanf(line, "%d %d", &g_ep.year, &g_ep.number);
    fclose(f);
}

static void settings_save(void) {
    char dir[1100], path[1200];
    if (!notes_dir(dir, sizeof dir)) return;
    tl_make_dirs(dir);
    snprintf(path, sizeof path, "%s/serie.txt", dir);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    fprintf(f, "%s\n%d %d\n", g_ep.root, g_ep.year, g_ep.number);
    fclose(f);
}

static void note_flush(void) {
    char dir[1100];
    if (g_ep.note_dirty && g_ep.note_shot >= 0 && g_ep.note_shot < g_ep.ep.count && notes_dir(dir, sizeof dir))
        episode_note_save(dir, g_ep.ep.dir, g_ep.ep.shots[g_ep.note_shot].name, g_ep.note);
    g_ep.note_dirty = false;
}

static void rescan(void) {
    note_flush();
    g_ep.note_shot = -1;
    episode_free(&g_ep.ep);
    g_ep.err[0] = '\0';
    g_ep.year_count = episode_numbered_dirs(g_ep.root, g_ep.years, 64);
    bool has_year = false;
    for (int i = 0; i < g_ep.year_count; i++) has_year = has_year || g_ep.years[i] == g_ep.year;
    if (!has_year && g_ep.year_count) g_ep.year = g_ep.years[g_ep.year_count - 1];
    char ydir[1100];
    snprintf(ydir, sizeof ydir, "%s/%d", g_ep.root, g_ep.year);
    g_ep.number_count = g_ep.year_count ? episode_numbered_dirs(ydir, g_ep.numbers, 256) : 0;
    bool has_num = false;
    for (int i = 0; i < g_ep.number_count; i++) has_num = has_num || g_ep.numbers[i] == g_ep.number;
    if (!has_num && g_ep.number_count) g_ep.number = g_ep.numbers[g_ep.number_count - 1];
    if (!g_ep.year_count) snprintf(g_ep.err, sizeof g_ep.err, "%s", "a pasta da série não foi encontrada (ou não tem pastas de ano)");
    else if (!g_ep.number_count) snprintf(g_ep.err, sizeof g_ep.err, "%s", "o ano não tem pastas de episódio");
    else {
        char edir[1200];
        snprintf(edir, sizeof edir, "%s/%d", ydir, g_ep.number);
        episode_scan(edir, &g_ep.ep, g_ep.err, sizeof g_ep.err);
    }
    g_ep.scanned = true;
}

// For the watched in-app test: the series' folder, and what the last reading found
void ui_episode_set_root(const char* root, int year, int number) {
    if (!g_ep.loaded_settings) settings_load();
    snprintf(g_ep.root, sizeof g_ep.root, "%s", root);
    g_ep.year = year, g_ep.number = number;
    g_ep.scanned = false;
}

int ui_episode_shot_count(int* with_playblast, bool* is_open) {
    int n = 0;
    for (int i = 0; i < g_ep.ep.count; i++) n += g_ep.ep.shots[i].state == EP_STATE_PLAYBLAST ? 1 : 0;
    if (with_playblast) *with_playblast = n;
    if (is_open) *is_open = g_ep.open;
    return g_ep.scanned ? g_ep.ep.count : -1;
}

void ui_episode_close(void) {
    note_flush();
    g_ep.open = false;
    g_ep.loaded_settings = false; // the next opening reads the remembered folder again
    episode_free(&g_ep.ep);
    g_ep.note_shot = -1;
}

void ui_episode_open(App* app) {
    (void)app;
    g_ep.open = true;
    g_ep.scanned = false;
}

void ui_episode_draw(App* app) {
    if (!g_ep.open) return;
    if (!g_ep.loaded_settings) settings_load();
    if (!g_ep.scanned) rescan();
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(760.0f * sc, 520.0f * sc), ImGuiCond_FirstUseEver);
    bool open = true;
    if (igBegin(TR("Episódio"), &open, ImGuiWindowFlags_NoCollapse)) {
        igTextDisabled("%s", TR("Pasta da série (só leitura: nada é gravado nela)"));
        igSetNextItemWidth(igGetContentRegionAvail().x - 110.0f * sc);
        if (igInputText("##root", g_ep.root, sizeof g_ep.root, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL)) settings_save(), rescan();
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Atualizar"), ICON_NONE, 100.0f * sc)) settings_save(), rescan();
        ui_tooltip(TR("Lê de novo as pastas do episódio"), -1);
        char label[32];
        snprintf(label, sizeof label, "%d", g_ep.year);
        igSetNextItemWidth(90.0f * sc);
        if (igBeginCombo(TR("Ano"), label, 0)) {
            for (int i = 0; i < g_ep.year_count; i++) {
                snprintf(label, sizeof label, "%d", g_ep.years[i]);
                if (igSelectable_Bool(label, g_ep.years[i] == g_ep.year, 0, V2(0, 0))) g_ep.year = g_ep.years[i], g_ep.number = 0, settings_save(), rescan();
            }
            igEndCombo();
        }
        igSameLine(0.0f, 16.0f * sc);
        snprintf(label, sizeof label, "%d", g_ep.number);
        igSetNextItemWidth(90.0f * sc);
        // its own id by the label ("Episódio" is also the window's title): a PushID/PopID around BeginCombo popped the
        // id of the combo's popup window once it opened (report #154: "Calling PopID() too many times!")
        char num_label[96];
        snprintf(num_label, sizeof num_label, "%s##epnum", TR("Episódio"));
        bool num_open = igBeginCombo(num_label, label, 0);
        if (num_open) {
            for (int i = 0; i < g_ep.number_count; i++) {
                snprintf(label, sizeof label, "%d", g_ep.numbers[i]);
                if (igSelectable_Bool(label, g_ep.numbers[i] == g_ep.number, 0, V2(0, 0))) g_ep.number = g_ep.numbers[i], settings_save(), rescan();
            }
            igEndCombo();
        }
        if (g_ep.err[0]) igTextColored(V4(0.95f, 0.45f, 0.35f, 1.0f), "%s", TR(g_ep.err));
        const Episode* e = &g_ep.ep;
        if (e->dir[0] && !g_ep.err[0]) {
            int by_state[EP_STATE_COUNT] = { 0 };
            for (int i = 0; i < e->count; i++) by_state[e->shots[i].state]++;
            igText(TR("%d cenas: %d em layout, %d com prévia, %d em animação, %d com playblast da última versão"), e->count, by_state[EP_STATE_LAYOUT], by_state[EP_STATE_PREVIEW],
                   by_state[EP_STATE_ANIMATION], by_state[EP_STATE_PLAYBLAST]);
            igTextDisabled(TR("Roteiro: %s   Personagens: %d   Cenários: %d   Áudios: %d"), e->script[0] ? e->script : TR("(sem roteiro)"), e->characters, e->maps, e->audios);
            if (igBeginTable("##epshots", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY,
                             V2(0, igGetContentRegionAvail().y - 150.0f * sc), 0.0f)) {
                igTableSetupColumn(TR("Cena"), 0, 1.0f, 0);
                igTableSetupColumn(TR("Estado"), 0, 1.2f, 0);
                igTableSetupColumn(TR("Layout"), 0, 1.4f, 0);
                igTableSetupColumn(TR("Prévia"), 0, 1.4f, 0);
                igTableSetupColumn(TR("Animação"), 0, 1.6f, 0);
                igTableSetupColumn(TR("Playblast"), 0, 2.4f, 0);
                igTableHeadersRow();
                for (int i = 0; i < e->count; i++) {
                    const EpisodeShot* s = &e->shots[i];
                    char path[1400];
                    igPushID_Int(i);
                    igTableNextRow(0, 0.0f);
                    igTableNextColumn();
                    if (igSelectable_Bool(s->name, i == g_ep.note_shot, 0, V2(0, 0)) && i != g_ep.note_shot) {
                        note_flush();
                        g_ep.note_shot = i;
                        char dir[1100];
                        if (notes_dir(dir, sizeof dir)) episode_note_load(dir, e->dir, s->name, g_ep.note, sizeof g_ep.note);
                    }
                    igTableNextColumn();
                    if (s->state == EP_STATE_ANIMATION || s->state == EP_STATE_PLAYBLAST) igText("%s v%02d", TR(episode_state_label(s->state)), s->anim_version);
                    else igTextUnformatted(TR(episode_state_label(s->state)), NULL);
                    igTableNextColumn();
                    igTextUnformatted(s->layout[0] ? s->layout : "-", NULL);
                    igTableNextColumn();
                    if (s->preview[0]) {
                        igPushID_Str("prev");
                        if (igSmallButton(TR("Ver"))) {
                            episode_file_path(e, "Preview", s->preview, path, sizeof path);
                            app_open_external(path);
                        }
                        igPopID();
                        ui_tooltip(s->preview, -1);
                    } else igTextUnformatted("-", NULL);
                    igTableNextColumn();
                    if (s->anim_version > 0) igText("%s (%d)", s->anim, s->anim_versions);
                    else igTextUnformatted("-", NULL);
                    igTableNextColumn();
                    if (s->playblast[0]) {
                        igPushID_Str("blast");
                        if (igSmallButton(TR("Ver"))) {
                            episode_file_path(e, "Animacao", s->playblast, path, sizeof path);
                            app_open_external(path);
                        }
                        igPopID();
                        igSameLine(0.0f, 6.0f * sc);
                        if (s->playblast_version != s->anim_version) igTextColored(V4(0.95f, 0.75f, 0.3f, 1.0f), TR("v%02d (a última versão é a v%02d)"), s->playblast_version, s->anim_version);
                        else igTextUnformatted(s->playblast, NULL);
                    } else igTextUnformatted("-", NULL);
                    igPopID();
                }
                igEndTable();
            }
            if (g_ep.note_shot >= 0 && g_ep.note_shot < e->count) {
                igText(TR("Notas de %s (ficam nas configurações do programa, não na pasta da série)"), e->shots[g_ep.note_shot].name);
                if (igInputTextMultiline("##epnote", g_ep.note, sizeof g_ep.note, V2(-1.0f, 90.0f * sc), 0, NULL, NULL)) g_ep.note_dirty = true;
                if (igIsItemDeactivatedAfterEdit()) note_flush();
            } else igTextDisabled("%s", TR("Clique numa cena para ver e escrever as notas dela"));
            if (e->movie_count) {
                igTextDisabled("%s", TR("Vídeos do episódio"));
                for (int i = 0; i < e->movie_count; i++) {
                    igPushID_Int(9000 + i);
                    if (igSmallButton(e->movies[i])) {
                        char path[1400];
                        episode_file_path(e, "Preview", e->movies[i], path, sizeof path);
                        app_open_external(path);
                    }
                    igPopID();
                }
            }
        }
    }
    igEnd();
    if (!open) {
        note_flush();
        g_ep.open = false;
    }
}
