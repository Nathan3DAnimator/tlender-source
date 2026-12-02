// Render properties > Motion Blur (Blender's panel with Cycles' options): on, shutter, position, motion steps, the
// shutter curve (an editor with Blender's presets), the rolling shutter, and the Vector pass.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "kernel/kernel_types.h"
#include "render.h"
#include "ui.h"

static void prop_label(const char* text) {
    igAlignTextToFramePadding();
    igTextUnformatted(text, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

static void undo_after_edit(App* app, const char* label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

// Blender's shutter curve presets (render.shutter_curve_preset: the shape rising to the middle and back, as
// curvemap_reset with CURVEMAP_SLOPE_POS_NEG): Smooth, Sphere, Root, Sharp, Linear, Max.
typedef enum { MBC_SMOOTH, MBC_SPHERE, MBC_ROOT, MBC_SHARP, MBC_LINEAR, MBC_MAX, MBC_COUNT } MbCurvePreset;
static const char* const PRESET_LABELS[MBC_COUNT] = { N_("Suave"), N_("Esfera"), N_("Raiz"), N_("Agudo"), N_("Linear"), N_("Máximo") };

void ui_motion_curve_preset(float* curve, int preset) {
    for (int i = 0; i < MB_CURVE_POINTS; i++) {
        float u = 1.0f - fabsf(2.0f * (float)i / (MB_CURVE_POINTS - 1) - 1.0f); // 0 at the ends, 1 in the middle
        float y = 1.0f;
        switch (preset) {
        case MBC_SMOOTH: y = u * u * (3.0f - 2.0f * u); break;
        case MBC_SPHERE: y = sqrtf(fmaxf(0.0f, 1.0f - (1.0f - u) * (1.0f - u))); break;
        case MBC_ROOT: y = sqrtf(u); break;
        case MBC_SHARP: y = u * u; break;
        case MBC_LINEAR: y = u; break;
        default: y = 1.0f; break;
        }
        curve[i] = y;
    }
}

// The curve: openness over the shutter time; dragging moves the nearest point up and down.
static void curve_editor(App* app, float* curve) {
    float sc = app->ui_scale;
    ImVec2_c p0 = igGetCursorScreenPos();
    float w = igGetContentRegionAvail().x;
    float h = 70.0f * sc;
    igInvisibleButton("##mbcurve", V2(w, h), 0);
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 bg = igGetColorU32_Col(ImGuiCol_FrameBg, 1.0f), line = igGetColorU32_Col(ImGuiCol_PlotLines, 1.0f);
    ImU32 grid = igGetColorU32_Col(ImGuiCol_Border, 1.0f);
    ImDrawList_AddRectFilled(dl, p0, V2(p0.x + w, p0.y + h), bg, 3.0f * sc, 0);
    for (int g = 1; g < 4; g++) {
        float x = p0.x + w * (float)g / 4.0f;
        ImDrawList_AddLine(dl, V2(x, p0.y), V2(x, p0.y + h), grid, 1.0f);
    }
    ImVec2_c pts[MB_CURVE_POINTS];
    for (int i = 0; i < MB_CURVE_POINTS; i++) {
        float y = curve[i] < 0.0f ? 0.0f : (curve[i] > 1.0f ? 1.0f : curve[i]);
        pts[i] = V2(p0.x + w * (float)i / (MB_CURVE_POINTS - 1), p0.y + h - 4.0f * sc - (h - 8.0f * sc) * y);
    }
    ImDrawList_AddPolyline(dl, pts, MB_CURVE_POINTS, line, 2.0f * sc, 0);
    for (int i = 0; i < MB_CURVE_POINTS; i++) ImDrawList_AddCircleFilled(dl, pts[i], 2.5f * sc, line, 8);
    if (igIsItemActive()) {
        ImVec2_c m = igGetMousePos();
        int i = (int)lroundf((m.x - p0.x) / w * (MB_CURVE_POINTS - 1));
        if (i < 0) i = 0;
        if (i > MB_CURVE_POINTS - 1) i = MB_CURVE_POINTS - 1;
        float y = (p0.y + h - 4.0f * sc - m.y) / (h - 8.0f * sc);
        curve[i] = y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);
    }
    if (igIsItemDeactivated()) undo_push(app, N_("Curva do obturador"));
    igSetItemTooltip("%s", TR("Abertura do obturador ao longo do tempo: arraste para mudar os pontos"));
}

void ui_motion_blur_panel(App* app, RenderSettings* r) {
    igSeparatorText(TR("Desfoque de movimento"));
    if (igCheckbox(TR("Desfoque de movimento##mb"), &r->motion_blur)) undo_push(app, N_("Desfoque de movimento"));
    igSetItemTooltip("%s", TR("Objetos, deformações (armature, shape keys) e a câmera borrados pelo movimento durante o "
                              "obturador, no Ray Tracing e no Render X"));
    igBeginDisabled(!r->motion_blur);
    const char* positions[3] = { TR("Início no quadro"), TR("Centralizado no quadro"), TR("Fim no quadro") };
    prop_label(TR("Posição"));
    int pos = r->mb_position;
    if (igCombo_Str_arr("##mbpos", &pos, positions, 3, -1)) {
        r->mb_position = pos;
        undo_push(app, N_("Posição do obturador"));
    }
    prop_label(TR("Obturador"));
    igDragFloat("##mbshutter", &r->mb_shutter, 0.01f, 0.0f, 100.0f, TR("%.2f quadros"), ImGuiSliderFlags_AlwaysClamp);
    undo_after_edit(app, N_("Obturador"));
    igSetItemTooltip("%s", TR("Tempo que o obturador fica aberto, em quadros (0,5 = meio quadro, o padrão do Blender)"));
    prop_label(TR("Passos de movimento"));
    int steps = r->mb_steps;
    ui_next_limits(UI_HARD_RANGE); // the motion steps' arrays
    if (ui_slider_int("##mbsteps", &steps, 1, 3, "%d")) r->mb_steps = steps;
    undo_after_edit(app, N_("Passos de movimento"));
    int K = (1 << r->mb_steps) + 1;
    if (K > MB_MAX_STEPS) K = MB_MAX_STEPS;
    igSetItemTooltip(TR("Posições avaliadas ao longo do obturador (%d): mais passos seguem curvas e deformações rápidas"), K);

    igTextDisabled("%s", TR("Curva do obturador"));
    curve_editor(app, r->mb_curve);
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x * (MBC_COUNT - 1)) / MBC_COUNT;
    for (int p = 0; p < MBC_COUNT; p++) {
        if (p) igSameLine(0, -1);
        igPushID_Int(p);
        if (igButton(TR(PRESET_LABELS[p]), V2(bw, 0))) {
            ui_motion_curve_preset(r->mb_curve, p);
            undo_push(app, N_("Curva do obturador"));
        }
        igPopID();
    }

    const char* rolling[2] = { TR("Nenhum"), TR("De cima para baixo") };
    prop_label(TR("Rolling shutter"));
    int roll = r->mb_rolling;
    if (igCombo_Str_arr("##mbroll", &roll, rolling, 2, -1)) {
        r->mb_rolling = roll;
        undo_push(app, N_("Rolling shutter"));
    }
    igSetItemTooltip("%s", TR("Câmeras de celular e de vídeo leem as linhas da imagem uma depois da outra (Cycles)"));
    if (r->mb_rolling == MB_ROLLING_TOP) {
        prop_label(TR("Duração"));
        ui_slider_float("##mbrolldur", &r->mb_rolling_duration, 0.0f, 1.0f, "%.2f");
        undo_after_edit(app, N_("Rolling shutter"));
        igSetItemTooltip("%s", TR("Mistura do rolling shutter (0) com o desfoque de movimento comum (1)"));
    }
    igEndDisabled();
    // The footage's rolling shutter (R5): used without Motion Blur; Setup Tracking Scene fills it from the clip
    igBeginDisabled(r->motion_blur);
    prop_label(TR("Leitura do sensor"));
    ui_slider_float("##rsreadout", &r->rolling_readout, 0.0f, 1.0f, TR("%.3f quadro"));
    undo_after_edit(app, N_("Rolling shutter"));
    igSetItemTooltip("%s", TR("Rolling shutter da filmagem, sem desfoque: quanto tempo o sensor leva para ler a imagem inteira, em quadros "
                              "(0 desliga). Cada linha do render vê a cena no instante em que o sensor a leu, e o 3D encaixa na "
                              "filmagem linha a linha. Montar cena do tracking preenche com o valor do clipe."));
    if (r->rolling_readout > 0.0f) {
        const char* axes[4] = { TR("De cima para baixo"), TR("De baixo para cima"), TR("Da esquerda para a direita"), TR("Da direita para a esquerda") };
        prop_label(TR("Sentido da leitura"));
        int ax = r->rolling_axis >= 0 && r->rolling_axis < 4 ? r->rolling_axis : 0;
        if (igCombo_Str_arr("##rsaxis", &ax, axes, 4, -1)) {
            r->rolling_axis = ax;
            undo_push(app, N_("Rolling shutter"));
        }
        igSetItemTooltip("%s", TR("Por onde o sensor começa a ler: celular deitado lê de cima para baixo; em pé, as linhas do sensor são as colunas do vídeo"));
    }
    igEndDisabled();
    // S35: hair, particles, instances and volumes over the shutter (off: only what the animation moves, as before)
    igBeginDisabled(!r->motion_blur);
    if (igCheckbox(TR("Simulações e instâncias"), &r->mb_extra)) undo_push(app, N_("Desfoque de simulações e instâncias"));
    igSetItemTooltip("%s", TR("Desfoca também o que uma simulação ou um instanciador move: hair numa superfície que se mexe, partículas "
                              "(esferas e objetos instanciados, pela velocidade), instâncias de coleção e o gás de volumes com grade de "
                              "velocidade (fumaça e fogo recém-simulados, arquivos VDB com \"velocity\"). No Tempo real vale para o "
                              "render final (F12)."));
    igEndDisabled();
    if (igCheckbox(TR("Passe Vector"), &r->pass_vector)) undo_push(app, N_("Passe Vector"));
    igSetItemTooltip("%s", TR("Movimento de cada pixel em pixels por quadro (para o Vector Blur do compositor). Como no "
                              "Cycles, só sem o desfoque de movimento."));
}
