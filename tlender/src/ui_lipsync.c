// "Lip sync" in a mesh's Data tab (plan item I16; app_lipsync.h): the sound file, the line's text, where it starts,
// and the button that writes the visemes' keys. Drawn by ui.c after the correctives by pose.
#include <stdio.h>
#include <string.h>

#include "app_lipsync.h"
#include "audio.h"
#include "i18n.h"
#include "icons.h"
#include "platform.h"
#include "ui.h"

static struct {
    char path[1024];
    char text[4096];
    int start;
    bool start_set;
    float strength;
} g_ls = { .strength = 1.0f };

void ui_lipsync_panel(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return;
    igSeparatorText(TR("Lip sync"));
    float sc = app->ui_scale, bh = igGetFrameHeight();
    if (!g_ls.start_set) g_ls.start = s->frame_start, g_ls.start_set = true;
    igTextDisabled("%s", TR("Som da fala"));
    igSetNextItemWidth(igGetContentRegionAvail().x - bh - igGetStyle()->ItemSpacing.x);
    igInputText("##lspath", g_ls.path, sizeof g_ls.path, 0, NULL, NULL);
    igSameLine(0.0f, -1.0f);
    if (ui_icon_button_ex("##lsbrowse", ICON_DROPDOWN, false, NULL, bh, bh, icon_size(), 0, 0))
        platform_file_dialog_ext(app->window, false, TR("Som da fala"), audio_file_extensions(), g_ls.path, sizeof g_ls.path);
    ui_tooltip(TR("Escolher o arquivo de som da fala (WAV, FLAC, MP3...)"), -1);
    igTextDisabled("%s", TR("Texto da fala (como está no roteiro)"));
    igInputTextMultiline("##lstext", g_ls.text, sizeof g_ls.text, V2(-1.0f, 70.0f * sc), 0, NULL, NULL);
    ui_tooltip(TR("O que é dito no som, em português. Escreva números por extenso. A pontuação marca as pausas."), -1);
    ui_prop_slider_int(TR("Quadro inicial"), &g_ls.start, s->frame_start, s->frame_end > s->frame_start ? s->frame_end : s->frame_start + 1, "%d");
    ui_tooltip(TR("Quadro da cena em que o som começa"), -1);
    igSameLine(0.0f, -1.0f);
    if (ui_button(TR("Quadro atual"), ICON_NONE, 0.0f)) g_ls.start = s->frame_current;
    ui_prop_slider_float(TR("Força"), &g_ls.strength, 0.1f, 1.5f, "%.2f");
    ui_tooltip(TR("Multiplica a abertura de todos os visemas"), -1);
    if (ui_button(TR("Gerar keys dos visemas"), ICON_NONE, 0.0f)) app_lipsync_run(app, g_ls.path, g_ls.text, (float)g_ls.start, g_ls.strength, NULL);
    ui_tooltip(TR("O texto vira fonemas, os fonemas são colocados no som e viram keys comuns nas shape keys de visema da malha (viseme_PP, viseme_aa...); "
                  "sem elas, nas shapes ARKit (jawOpen, mouthPucker...); sem nenhuma, as chaves de visema são criadas vazias para você modelar"),
               -1);
}
