// The Bake Sound to F-Curves popup of the Graph Editor (plan item I38; sound_bake.h): the file, the band, the envelope
// and the channel of the active object.
#include <stdio.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include "action.h"
#include "app.h"
#include "audio.h"
#include "i18n.h"
#include "platform.h"
#include "sound_bake.h"
#include "ui.h"
#include "ui_soundbake.h"

static bool s_open, s_init;
static char s_path[TL_PATH_MAX];
static SoundBakeSettings s_set;
static int s_channel = CH_LOC_Z;

void ui_soundbake_open(void) { s_open = true; }

bool app_sound_bake(App* app, const char* path, int channel, const SoundBakeSettings* b) {
    Scene* s = &app->scene;
    char err[192] = "";
    int n = sound_bake_channel(s, s->active, channel, path, b, err, sizeof err);
    if (n < 0) {
        app_set_status(app, "%s", err);
        return false;
    }
    app_anim_changed(app);
    undo_push(app, N_("Assar som em F-curves"));
    app_set_status(app, TR("Som assado: %d keys"), n);
    return true;
}

void ui_soundbake_draw(App* app) {
    if (!s_init) {
        sound_bake_defaults(&s_set);
        s_init = true;
    }
    if (s_open) {
        igOpenPopup_Str("##soundbake", 0);
        s_open = false;
    }
    if (!igBeginPopup("##soundbake", 0)) return;
    igSeparatorText(TR("Assar som em F-curves"));
    igSetNextItemWidth(260.0f * app->ui_scale);
    igInputText(TR("Arquivo##sbake"), s_path, sizeof s_path, 0, NULL, NULL);
    igSameLine(0.0f, 4.0f * app->ui_scale);
    if (igButton("...##sbake", V2(0, 0))) {
        char picked[TL_PATH_MAX];
        snprintf(picked, sizeof picked, "%s", s_path);
        if (platform_file_dialog_ext(app->window, false, TR("Arquivos de som"), audio_file_extensions(), picked, sizeof picked))
            snprintf(s_path, sizeof s_path, "%s", picked);
    }
    static const char* const channels[9] = { "X", "Y", "Z", "X", "Y", "Z", "X", "Y", "Z" };
    static const char* const groups[3] = { N_("Localização"), N_("Rotação"), N_("Escala") };
    char label[64];
    snprintf(label, sizeof label, "%s %s", TR(groups[s_channel / 3]), channels[s_channel]);
    if (igBeginCombo(TR("Canal##sbake"), label, 0)) {
        for (int c = 0; c < 9; c++) {
            snprintf(label, sizeof label, "%s %s", TR(groups[c / 3]), channels[c]);
            if (igSelectable_Bool(label, c == s_channel, 0, V2(0, 0))) s_channel = c;
        }
        igEndCombo();
    }
    igDragFloat(TR("Frequência baixa##sbake"), &s_set.low_hz, 1.0f, 0.0f, 100000.0f, "%.0f Hz", 0);
    igDragFloat(TR("Frequência alta##sbake"), &s_set.high_hz, 10.0f, 0.0f, 100000.0f, "%.0f Hz", 0);
    igDragFloat(TR("Ataque##sbake"), &s_set.attack_s, 0.001f, 0.0f, 2.0f, "%.3f s", 0);
    igDragFloat(TR("Liberação##sbake"), &s_set.release_s, 0.001f, 0.0f, 5.0f, "%.3f s", 0);
    igDragFloat(TR("Amplitude##sbake"), &s_set.amplitude, 0.01f, -100.0f, 100.0f, "%.3f", 0);
    igDragFloat(TR("Deslocamento##sbake"), &s_set.offset, 0.01f, -1000.0f, 1000.0f, "%.3f", 0);
    igCheckbox(TR("Somar ao valor atual##sbake"), &s_set.additive);
    igTextDisabled(TR("Objeto ativo, quadros %d a %d"), app->scene.frame_start, app->scene.frame_end);
    if (igButton(TR("Assar##sbake"), V2(-1, 0))) {
        if (app_sound_bake(app, s_path, s_channel, &s_set)) igCloseCurrentPopup();
    }
    igEndPopup();
}
