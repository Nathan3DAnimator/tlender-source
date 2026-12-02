// "Shots" in the Output tab (plan item P4; app_shots.h, shots.h): the cut list of the episode (name, frames, camera),
// the switch that makes the render camera follow it, and the episode's render queue. Drawn by ui_output.c.
#include <stdio.h>
#include <string.h>

#include "app_shots.h"
#include "i18n.h"
#include "icons.h"
#include "shots.h"
#include "app_takes.h"
#include "takes.h"
#include "ui.h"

static struct {
    int accum;
    bool video;
} g_sq = { 1, true };

void ui_shots_panel(App* app) {
    Scene* s = &app->scene;
    igSeparatorText(TR("Shots"));
    float sc = app->ui_scale, bh = igGetFrameHeight();
    ShotList* l = s->shots;
    if (l && l->count) {
        bool use = l->use;
        if (igCheckbox(TR("O corte segue os shots"), &use)) app_shots_set_use(app, use);
        ui_tooltip(TR("A câmera do render e da vista de câmera, em cada quadro, é a câmera do shot que contém esse quadro"), -1);
        for (int i = 0; i < l->count; i++) {
            Shot* sh = &l->shots[i];
            igPushID_Int(i);
            bool en = sh->enabled;
            if (igCheckbox("##en", &en)) app_shot_set_enabled(app, i, en);
            ui_tooltip(TR("Este shot entra na fila de render"), -1);
            igSameLine(0.0f, 4.0f * sc);
            char name[TL_SHOT_NAME_LEN];
            snprintf(name, sizeof name, "%s", sh->name);
            igSetNextItemWidth(90.0f * sc);
            if (igInputText("##name", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL)) app_shot_rename(app, i, name);
            igSameLine(0.0f, 4.0f * sc);
            int range[2] = { sh->start, sh->end };
            igSetNextItemWidth(110.0f * sc);
            bool changed = igDragInt2("##range", range, 1.0f, -100000, 1000000, "%d", 0);
            bool done = igIsItemDeactivatedAfterEdit();
            if (changed || done) {
                app_shot_set_range(app, i, range[0], range[1], done);
                if (done) {
                    igPopID();
                    break; // the list may have been reordered
                }
            }
            ui_tooltip(TR("Primeiro e último quadro do shot"), -1);
            igSameLine(0.0f, 4.0f * sc);
            igSetNextItemWidth(igGetContentRegionAvail().x - 2.0f * (bh + igGetStyle()->ItemSpacing.x));
            if (igBeginCombo("##cam", sh->camera[0] ? sh->camera : TR("(a da cena)"), 0)) {
                if (igSelectable_Bool(TR("(a da cena)"), !sh->camera[0], 0, V2(0, 0))) app_shot_set_camera(app, i, -1);
                for (int o = 0; o < s->object_count; o++) {
                    if (s->objects[o].type != OBJ_CAMERA) continue;
                    if (igSelectable_Bool(s->objects[o].name, strcmp(sh->camera, s->objects[o].name) == 0, 0, V2(0, 0))) app_shot_set_camera(app, i, o);
                }
                igEndCombo();
            }
            igSameLine(0.0f, -1.0f);
            if (ui_icon_button_ex("##go", ICON_TRIA_UP, i == l->active, NULL, bh, bh, icon_size(), 0, 0)) app_shot_goto(app, i);
            ui_tooltip(TR("Ir ao primeiro quadro do shot"), -1);
            igSameLine(0.0f, -1.0f);
            if (ui_icon_button_ex("##del", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) {
                app_shot_remove(app, i);
                igPopID();
                break;
            }
            ui_tooltip(TR("Remover o shot"), -1);
            if (s->takes && s->takes->count) { // I37: the take this shot is rendered with
                igIndent(bh + 4.0f * sc);
                igSetNextItemWidth(200.0f * sc);
                char label[TL_SHOT_NAME_LEN + 16];
                snprintf(label, sizeof label, "%s", sh->take[0] ? sh->take : TR("(sem take)"));
                if (igBeginCombo("##take", label, 0)) {
                    if (igSelectable_Bool(TR("(sem take)"), !sh->take[0], 0, V2(0, 0))) app_shot_set_take(app, i, -1);
                    for (int k = 0; k < s->takes->count; k++)
                        if (igSelectable_Bool(s->takes->takes[k].name, strcmp(sh->take, s->takes->takes[k].name) == 0, 0, V2(0, 0))) app_shot_set_take(app, i, k);
                    igEndCombo();
                }
                ui_tooltip(TR("O take com que este shot é renderizado na fila (materiais, visibilidade e, se o shot não tiver câmera, a câmera do take)"), -1);
                igUnindent(bh + 4.0f * sc);
            }
            igPopID();
        }
    }
    if (ui_button(TR("Novo shot"), ICON_ADD, 0.0f)) app_shot_add(app);
    ui_tooltip(TR("Um shot depois do último (48 quadros; o primeiro pega o intervalo da cena), filmado pela câmera ativa"), -1);
    l = s->shots;
    if (!l || !l->count) return;
    igSameLine(0.0f, -1.0f);
    if (ui_button(TR("Intervalo da cena pelos shots"), ICON_NONE, 0.0f)) app_shots_fit_range(app);
    ui_tooltip(TR("O intervalo de quadros da cena passa a ir do começo do primeiro shot ao fim do último"), -1);
    igTextDisabled("%s", TR("Fila de render do episódio"));
    ui_prop_slider_int(TR("Sub-quadros por quadro"), &g_sq.accum, 1, 32, "%d");
    ui_tooltip(TR("Acumulação: cada quadro é a média de vários renders espalhados pelo obturador (motion blur e anti-aliasing no tempo). "
                  "Cada sub-quadro é um render inteiro: o tempo multiplica."),
               -1);
    igCheckbox(TR("Vídeo final (.mp4)"), &g_sq.video);
    ui_tooltip(TR("Quando todos os quadros estiverem prontos, os shots são juntados na ordem do corte num vídeo ao lado da cena"), -1);
    if (ui_button(TR("Renderizar os shots em fila"), ICON_NONE, 0.0f)) app_shots_render_queue(app, g_sq.accum, g_sq.video);
    ui_tooltip(TR("Grava a fila ao lado da cena salva e roda num processo à parte (tlender.exe --queue): cada shot vai para a sua pasta; se o render for "
                  "interrompido, rodar de novo continua de onde parou"),
               -1);
    igSameLine(0.0f, -1.0f);
    if (ui_button(TR("Só gravar a fila"), ICON_NONE, 0.0f)) {
        char path[TL_PATH_MAX + 32];
        if (app_shots_write_queue(app, g_sq.accum, g_sq.video, path, sizeof path)) app_set_status(app, TR("Fila gravada: tlender.exe --queue \"%s\""), path);
    }
    if (ui_button(TR("Shots renderizados para o sequenciador"), ICON_NONE, 0.0f)) app_shots_to_sequencer(app);
    ui_tooltip(TR("Cada shot com quadros renderizados vira uma faixa de sequência de imagens no Sequenciador, no quadro em que começa: a edição do episódio"), -1);
}
