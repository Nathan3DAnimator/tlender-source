// Render properties > DLSS (dlss.h, dlss_settings.h): what NVIDIA DLSS does in the engine of the scene, its quality,
// and why it cannot run here.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dlss.h"
#include "ui.h"

static void prop_label(const char* text) {
    igAlignTextToFramePadding();
    igTextUnformatted(text, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

static bool combo(App* app, const char* label, const char* id, int* v, const char* const* items, int n, const char* undo,
                  const char* tip) {
    prop_label(TR(label));
    const char* shown[8];
    for (int i = 0; i < n && i < 8; i++) shown[i] = TR(items[i]);
    int cur = *v >= 0 && *v < n ? *v : 0;
    bool changed = igCombo_Str_arr(id, &cur, shown, n, -1);
    if (changed) {
        *v = cur;
        undo_push(app, undo);
    }
    if (tip) igSetItemTooltip("%s", TR(tip));
    return changed;
}

static void quality_combo(App* app, const char* label, const char* id, int* q) {
    const char* names[DLSS_QUALITY_COUNT];
    for (int i = 0; i < DLSS_QUALITY_COUNT; i++) names[i] = dlss_quality_name((DlssQuality)i);
    combo(app, label, id, q, names, DLSS_QUALITY_COUNT, N_("Qualidade do DLSS"),
          N_("Resolução em que o motor renderiza antes de o DLSS subir para o tamanho da saída (DLAA: a mesma, só o denoise)"));
}

void ui_dlss_panel(App* app) {
    RenderSettings* r = &app->scene.render;
    int e = r->engine >= 0 && r->engine < DLSS_ENGINES ? r->engine : 0;
    DlssSettings* ds = &r->dlss[e];
    igSeparatorText("NVIDIA DLSS");
    bool rr = dlss_available(DLSS_MODE_RR), sr = dlss_available(DLSS_MODE_SR);
    if (!rr && !sr) {
        igPushTextWrapPos(0.0f);
        igTextColored(V4(1.0f, 0.6f, 0.3f, 1.0f), "%s", TR(dlss_status()));
        igPopTextWrapPos();
        igTextDisabled("%s", TR("Sem DLSS: a viewport e o render usam o Open Image Denoise / o TSR."));
    } else {
        igTextDisabled(TR("Disponível: %s%s%s"), rr ? "Ray Reconstruction" : "", rr && sr ? ", " : "", sr ? "Super Resolution" : "");
    }
    const char* pt = getenv("TLENDER_DLSS_PASSTHROUGH"); // tests of the plumbing without DLSS (app.c)
    igBeginDisabled(!rr && !sr && !(pt && pt[0] == '1'));
    if (e == RENDER_ENGINE_REALTIME) {
        static const char* const modes[3] = { N_("Desligado (denoiser e TSR próprios)"),
                                              N_("Ray Reconstruction (denoise + super resolução)"),
                                              N_("Super Resolution (no lugar do TSR)") };
        combo(app, N_("Viewport"), "##dlssrtv", &ds->viewport, modes, 3, N_("DLSS da viewport"),
              N_("O DLSS no lugar do denoiser e do TSR do Tempo real na viewport"));
        if (ds->viewport != DLSS_RT_OFF) quality_combo(app, N_("Qualidade"), "##dlssrtq", &ds->quality);
        combo(app, N_("Render final"), "##dlssrtf", &ds->final, modes, 3, N_("DLSS do render"),
              N_("O DLSS no F12 e no Ctrl+F12 (na resolução do render)"));
    } else {
        static const char* const vmodes[3] = { N_("Nenhum (progressivo)"), "DLSS Ray Reconstruction", "Open Image Denoise" };
        static const char* const fmodes[2] = { "Open Image Denoise", "DLSS Ray Reconstruction" };
        igEndDisabled(); // the viewport denoiser: OIDN runs without DLSS
        combo(app, N_("Denoiser da viewport"), "##dlssv", &ds->viewport, vmodes, 3, N_("Denoiser da viewport"),
              N_("A viewport renderizada é denoisada enquanto renderiza, a cada passe (DLSS Ray Reconstruction a cada amostra; sem DLSS, o Open Image Denoise)"));
        if (ds->viewport == DLSS_DENOISER_DLSS && !rr && !(pt && pt[0] == '1'))
            igTextDisabled("%s", TR("Sem DLSS aqui: a viewport usa o Open Image Denoise."));
        if (ds->viewport != DLSS_DENOISER_OFF) {
            prop_label(TR("Amostra inicial"));
            int s0 = ds->start_sample;
            if (igDragInt("##dlssstart", &s0, 0.2f, 1, 4096, "%d", ImGuiSliderFlags_AlwaysClamp)) ds->start_sample = s0;
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Amostra inicial"));
            igSetItemTooltip("%s", TR("O Open Image Denoise da viewport começa nesta amostra (o Start Sample do Cycles); o DLSS denoisa desde a primeira"));
        }
        igBeginDisabled(!rr && !sr && !(pt && pt[0] == '1'));
        if (ds->viewport == DLSS_DENOISER_DLSS) quality_combo(app, N_("Qualidade"), "##dlssq", &ds->quality);
        igBeginDisabled(!r->denoise);
        combo(app, N_("Denoiser do render"), "##dlssf", &ds->final, fmodes, 2, N_("Denoiser do render"),
              N_("O denoiser do F12 e do Ctrl+F12 (com a opção Denoiser ligada). DLSS só no dispositivo GPU."));
        igEndDisabled();
    }
    igEndDisabled();
}
