// Properties of the volumetrics (volumetrics.h, rt_vol.h): World > Volumetric Fog, Light > Volumetric Light and, in the
// Real-Time engine's render panel, its volumes, froxels, depth of field and motion blur.
#include <stdio.h>
#include <string.h>

#include "render_fog.h"
#include "rt_engine.h"
#include "ui.h"

static void row(const char* label) {
    igAlignTextToFramePadding();
    igTextUnformatted(label, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

static void edited(App* app, const char* label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

static void tip(const char* text) { igSetItemTooltip("%s", TR(text)); }

void ui_world_fog_panel(App* app) {
    FogSettings* f = &app->scene.render.fog;
    bool on = f->enabled;
    bool open = ui_panel_begin("world_fog", TR("Névoa volumétrica"), f->enabled, &on);
    if (on != f->enabled) {
        f->enabled = on;
        undo_push(app, N_("Névoa volumétrica"));
    }
    if (!open) {
        ui_panel_end();
        return;
    }
    igBeginDisabled(!f->enabled);
    row(TR("Densidade"));
    igDragFloat("##fogd", &f->density, 0.001f, 0.0f, 100.0f, "%.4f /m", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
    edited(app, N_("Densidade da névoa"));
    tip(N_("Extinção na altura base (por metro), como a densidade da névoa da Unreal"));
    row(TR("Altura"));
    igDragFloat("##fogh", &f->height, 0.05f, -1e5f, 1e5f, "%.2f m", 0);
    edited(app, N_("Altura da névoa"));
    tip(N_("Altura onde a densidade vale o valor acima"));
    row(TR("Queda com a altura"));
    igDragFloat("##fogf", &f->falloff, 0.005f, 0.0f, 50.0f, "%.3f /m", ImGuiSliderFlags_AlwaysClamp);
    edited(app, N_("Queda da névoa"));
    tip(N_("Quanto a névoa afina subindo (0: a mesma em toda altura)"));
    row(TR("Cor"));
    if (igColorEdit3("##fogc", f->color, 0)) {}
    edited(app, N_("Cor da névoa"));
    tip(N_("Albedo: a parte da extinção que espalha a luz"));
    row(TR("Anisotropia"));
    ui_slider_float("##foga", &f->anisotropy, -0.95f, 0.95f, "%.2f");
    edited(app, N_("Anisotropia da névoa"));
    tip(N_("Henyey-Greenstein: positiva espalha para a frente (halos em volta das luzes)"));
    row(TR("Emissão"));
    igColorEdit3("##foge", f->emission, ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float);
    edited(app, N_("Emissão da névoa"));
    row(TR("Início"));
    igDragFloat("##fogs", &f->start, 0.1f, 0.0f, 1e6f, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
    edited(app, N_("Início da névoa"));
    tip(N_("Sem névoa mais perto que isto da câmera"));
    row(TR("Distância"));
    igDragFloat("##fogdist", &f->distance, 1.0f, 0.0f, 1e7f, "%.0f m", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
    edited(app, N_("Distância da névoa"));
    tip(N_("Sem névoa mais longe que isto da câmera (o horizonte ainda vê o céu)"));
    row(TR("Ruído"));
    ui_slider_float("##fogn", &f->noise, 0.0f, 1.0f, "%.2f");
    edited(app, N_("Ruído da névoa"));
    tip(N_("Fiapos: quanto um ruído 3D modula a densidade"));
    if (f->noise > 0.0f) {
        row(TR("Escala do ruído"));
        igDragFloat("##fogns", &f->noise_scale, 0.05f, 0.01f, 1e4f, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
        edited(app, N_("Escala do ruído da névoa"));
        row(TR("Vento"));
        igDragFloat3("##fogw", f->wind, 0.05f, -100.0f, 100.0f, "%.2f", 0);
        edited(app, N_("Vento da névoa"));
        tip(N_("Velocidade (m/s) com que o ruído anda pela cena"));
    }
    if (igButton(TR("Restaurar padrões"), V2(-1, 0))) {
        bool keep = f->enabled;
        fog_settings_defaults(f);
        f->enabled = keep;
        undo_push(app, N_("Restaurar padrões da névoa"));
    }
    igTextDisabled("%s", TR("Nos três motores: um meio que espalha a luz das lâmpadas (com sombras) e do mundo."));
    igEndDisabled();
    if (!f->enabled && render_world_fog(&app->scene, NULL))
        igTextWrapped("%s", TR("O Volume do mundo é homogêneo: o Tempo real o desenha como esta névoa (froxels), os path tracers como ele é."));
    ui_panel_end();
}

void ui_light_volumetric_panel(App* app, Object* o) {
    if (o->type != OBJ_LIGHT) return;
    LightVolumetric* v = &o->lx.vol;
    bool on = v->enabled;
    bool open = ui_panel_begin("lt_volumetric", TR("Luz volumétrica"), v->enabled, &on);
    if (on != v->enabled) {
        v->enabled = on;
        undo_push(app, N_("Luz volumétrica"));
    }
    if (!open) {
        ui_panel_end();
        return;
    }
    row(TR("Na névoa"));
    igDragFloat("##lvs", &v->scatter, 0.01f, 0.0f, 100.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    edited(app, N_("Luz na névoa"));
    tip(N_("Quanto da luz desta lâmpada a névoa volumétrica espalha (a intensidade de espalhamento volumétrico da Unreal)"));
    igSeparatorText(TR("Volume próprio"));
    igBeginDisabled(!v->enabled);
    row(TR("Intensidade"));
    igDragFloat("##lvd", &v->density, 0.002f, 0.0f, 100.0f, "%.3f /m", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
    edited(app, N_("Intensidade da luz volumétrica"));
    tip(N_("Espalhamento do volume da luz (por metro): o feixe visível, como as luzes volumétricas do Cinema 4D"));
    row(TR("Alcance"));
    igDragFloat("##lvr", &v->range, 0.05f, 0.01f, 1e5f, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
    edited(app, N_("Alcance da luz volumétrica"));
    tip(N_("Raio do volume: uma esfera; num holofote, dentro do cone; numa luz de área, na frente dela"));
    row(TR("Suavidade da borda"));
    ui_slider_float("##lvsoft", &v->soft, 0.0f, 1.0f, "%.2f");
    edited(app, N_("Borda da luz volumétrica"));
    row(TR("Anisotropia"));
    ui_slider_float("##lva", &v->anisotropy, -0.95f, 0.95f, "%.2f");
    edited(app, N_("Anisotropia da luz volumétrica"));
    row(TR("Ruído"));
    ui_slider_float("##lvn", &v->noise, 0.0f, 1.0f, "%.2f");
    edited(app, N_("Ruído da luz volumétrica"));
    if (v->noise > 0.0f) {
        row(TR("Escala do ruído"));
        igDragFloat("##lvns", &v->noise_scale, 0.01f, 0.01f, 1e4f, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
        edited(app, N_("Escala do ruído da luz volumétrica"));
    }
    if (igCheckbox(TR("Sombras volumétricas"), &v->shadows)) undo_push(app, N_("Sombras volumétricas"));
    tip(N_("Os objetos cortam os feixes (raios de sombra)"));
    if (o->light_type == LIGHT_SUN) igTextDisabled("%s", TR("O sol só aparece na névoa volumétrica do mundo."));
    igEndDisabled();
    ui_panel_end();
}

void ui_realtime_volumetrics(App* app) {
    RtSettings* t = &app->scene.render.rt;
    igSeparatorText(TR("Volumes, névoa, DOF e motion blur"));
    bool b = t->volumes != 0;
    if (igCheckbox(TR("Volumes"), &b)) {
        t->volumes = b;
        undo_push(app, N_("Volumes em tempo real"));
    }
    tip(N_("Fumaça, fogo, VDB e Principled Volume por ray marching com sombra própria (o material avaliado pelo kernel em texturas 3D)"));
    if (t->volumes) {
        row(TR("Amostras"));
        ui_slider_int("##rtvs", &t->vol_steps, 8, 256, "%d");
        edited(app, N_("Amostras dos volumes"));
        tip(N_("Passos de cada raio por um volume (o TSR acumula as posições sorteadas)"));
        row(TR("Resolução"));
        ui_next_limits(UI_HARD_RANGE); // a 3D grid (memory)
        ui_slider_int("##rtvr", &t->vol_resolution, 16, 256, "%d");
        edited(app, N_("Resolução dos volumes"));
        tip(N_("Voxels no eixo maior da textura do meio de cada volume (grades: a sua até este limite)"));
    }
    row(TR("Froxels"));
    {
        const char* q[3] = { "4 px", "8 px", "16 px" };
        int i = t->fog_px <= 4 ? 0 : t->fog_px <= 8 ? 1 : 2;
        if (igCombo_Str_arr("##rtfpx", &i, q, 3, -1)) {
            t->fog_px = i == 0 ? 4 : i == 1 ? 8 : 16;
            undo_push(app, N_("Froxels da névoa"));
        }
        tip(N_("Tamanho das células da névoa volumétrica na tela (menor: feixes mais nítidos, mais caro)"));
    }
    row(TR("Fatias"));
    ui_next_limits(UI_HARD_RANGE); // a 3D grid (memory)
    ui_slider_int("##rtfsl", &t->fog_slices, 16, 256, "%d");
    edited(app, N_("Fatias da névoa"));
    row(TR("Alcance da névoa"));
    igDragFloat("##rtfr", &t->fog_range, 1.0f, 1.0f, 1e5f, "%.0f m", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
    edited(app, N_("Alcance dos froxels"));
    tip(N_("Até onde vão os froxels (com sombras e feixes); além, a névoa analítica"));
    b = t->dof != 0;
    if (igCheckbox(TR("Profundidade de campo"), &b)) {
        t->dof = b;
        undo_push(app, N_("Profundidade de campo em tempo real"));
    }
    tip(N_("A profundidade de campo da câmera: na viewport por gather com tiles de CoC; no render final, amostras da lente (exata)"));
    if (t->dof) {
        row(TR("Amostras do DOF"));
        ui_slider_int("##rtds", &t->dof_samples, 4, 128, "%d");
        edited(app, N_("Amostras do DOF"));
    }
    b = t->motion_blur != 0;
    if (igCheckbox(TR("Desfoque de movimento"), &b)) {
        t->motion_blur = b;
        undo_push(app, N_("Desfoque de movimento em tempo real"));
    }
    tip(N_("O desfoque de movimento da cena (Render > Desfoque de movimento): na viewport por tiles de velocidade enquanto a animação toca; no render final, amostras do obturador (exata)"));
    if (t->motion_blur) {
        row(TR("Amostras do desfoque"));
        ui_slider_int("##rtms", &t->mb_samples, 2, 64, "%d");
        edited(app, N_("Amostras do desfoque"));
        if (!app->scene.render.motion_blur) igTextDisabled("%s", TR("Ligue o desfoque de movimento em Render > Desfoque de movimento."));
    }
    RtStats st;
    if (app_realtime_stats(app, &st)) {
        int nv = 0, nf = 0;
        bool fog = false, dof = false, mb = false;
        app_realtime_vol_stats(app, &nv, &nf, &fog, &dof, &mb);
        igTextDisabled(TR("Volumes: %d, froxels: %d, DOF: %s, desfoque: %s"), nv, nf, dof ? TR("sim") : TR("não"), mb ? TR("sim") : TR("não"));
    }
}
