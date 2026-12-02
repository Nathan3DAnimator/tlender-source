// The Lookdev tab of the 3D view's side panel (plan item I43; shown in the Lookdev workspace): the turntable of the
// active object, its variants (the scene's takes, takes.h) and the A/B comparison of two render snapshots.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include "app.h"
#include "i18n.h"
#include "image.h"
#include "imagelib.h"
#include "lookdev.h"
#include "platform.h"
#include "render.h"
#include "takes.h"
#include "ui.h"
#include "ui_lookdev.h"

static LookdevAB s_ab = { .split = 0.5f };
static int s_frames = 120;
static float s_elev = 15.0f;

LookdevAB* ui_lookdev_ab(void) { return &s_ab; }

bool app_lookdev_turntable(App* app, int frames, float elevation_deg) {
    Scene* s = &app->scene;
    int target = s->active;
    if (target < 0 || target >= s->object_count) {
        app_set_status(app, "%s", TR("Escolha o objeto do turntable (o ativo)"));
        return false;
    }
    int cam = lookdev_turntable(s, target, frames, elevation_deg);
    if (cam < 0) {
        app_set_status(app, "%s", TR("Não foi possível criar o turntable"));
        return false;
    }
    app_evaluate(app);
    undo_push(app, N_("Criar turntable"));
    app_set_status(app, TR("Turntable de %d quadros criado: ative a câmera dele e renderize a animação"), frames);
    return true;
}

bool app_lookdev_snapshot(App* app, bool b) {
    const float* rgb = app->render_is_denoised && app->render_denoised ? app->render_denoised : app->render_color;
    int w = app->render_status.width, h = app->render_status.height;
    if (!rgb || w <= 0 || h <= 0) {
        app_set_status(app, "%s", TR("Renderize primeiro (F12): a comparação guarda a imagem do render"));
        return false;
    }
    char label[64];
    snprintf(label, sizeof label, "%s", app->scene.takes && app->scene.takes->applied >= 0
                                            ? app->scene.takes->takes[app->scene.takes->applied].name
                                            : (b ? "B" : "A"));
    if (!lookdev_shot_take(b ? &s_ab.b : &s_ab.a, rgb, w, h, label)) return false;
    app_set_status(app, b ? TR("Render guardado como B (%s)") : TR("Render guardado como A (%s)"), label);
    return true;
}

bool app_lookdev_compare(App* app, const char* path) {
    if (!s_ab.a.rgb || !s_ab.b.rgb) {
        app_set_status(app, "%s", TR("Guarde dois renders (A e B) para comparar"));
        return false;
    }
    int w = s_ab.a.w, h = s_ab.a.h;
    float* rgb = malloc(sizeof *rgb * 3 * (size_t)w * (size_t)h);
    uint8_t* rgba = malloc(4 * (size_t)w * (size_t)h);
    bool ok = rgb && rgba && lookdev_compose_ab(&s_ab, rgb);
    if (ok) {
        render_tonemap_image(rgb, w, h, app->scene.render.exposure, app->scene.render.view_transform, rgba);
        ok = png_write_rgba(path, rgba, w, h);
    }
    free(rgb);
    free(rgba);
    if (!ok) {
        app_set_status(app, "%s", TR("Não foi possível gravar a comparação"));
        return false;
    }
    int im = imagelib_open(&app->scene, path, 0);
    app_set_status(app, TR("Comparação A|B gravada em %s (aberta no Editor de Imagem)"), path);
    return im >= 0;
}

void ui_lookdev_sidebar_body(App* app) {
    Scene* s = &app->scene;
    if (ui_panel_begin("ld_turntable", TR("Turntable"), true, NULL)) {
        const char* name = s->active >= 0 && s->active < s->object_count ? s->objects[s->active].name : TR("(nenhum)");
        ui_prop_label(TR("Objeto"));
        igTextUnformatted(name, NULL);
        ui_prop_int(TR("Quadros"), &s_frames, 1.0f, 2, 10000, "%d");
        ui_prop_float(TR("Elevação"), &s_elev, 0.5f, -89.0f, 89.0f, "%.1f°");
        if (ui_button(TR("Criar turntable"), ICON_CAMERA, -1)) app_lookdev_turntable(app, s_frames, s_elev);
        ui_tooltip(TR("Uma câmera gira em volta do objeto ativo: uma volta em Quadros, enquadrando o objeto"), -1);
    }
    ui_panel_end();
    if (ui_panel_begin("ld_variants", TR("Variantes"), true, NULL)) {
        int n = s->takes ? s->takes->count : 0;
        if (!n) igTextDisabled("%s", TR("Sem variantes: crie takes (material por slot, câmera) no painel Takes"));
        for (int i = 0; i < n; i++) {
            igPushID_Int(i);
            bool on = s->takes->applied == i;
            if (igSelectable_Bool(s->takes->takes[i].name, on, 0, V2(0, 0)) && !on) {
                int missing = 0;
                if (take_apply(s, i, &missing)) {
                    app_evaluate(app);
                    undo_push(app, N_("Aplicar variante"));
                }
            }
            igPopID();
        }
    }
    ui_panel_end();
    if (ui_panel_begin("ld_ab", TR("Comparar A/B"), true, NULL)) {
        if (ui_button(TR("Guardar o render como A"), ICON_NONE, 0)) app_lookdev_snapshot(app, false);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("como B"), ICON_NONE, 0)) app_lookdev_snapshot(app, true);
        igTextDisabled("A: %s  B: %s", s_ab.a.rgb ? s_ab.a.label : "-", s_ab.b.rgb ? s_ab.b.label : "-");
        ui_prop_slider_float(TR("Divisão"), &s_ab.split, 0.0f, 1.0f, "%.2f");
        if (s_ab.a.rgb && s_ab.b.rgb) igTextDisabled(TR("Diferença média: %.4f"), lookdev_ab_difference(&s_ab));
        if (ui_button(TR("Comparar lado a lado"), ICON_EDITOR_IMAGE, -1)) {
            char path[TL_PATH_MAX];
            const char* tmp = getenv("TEMP");
            if (!tmp || !tmp[0]) tmp = getenv("TMPDIR");
            snprintf(path, sizeof path, "%s/lookdev_A_B.png", tmp && tmp[0] ? tmp : ".");
            app_lookdev_compare(app, path);
        }
    }
    ui_panel_end();
}
