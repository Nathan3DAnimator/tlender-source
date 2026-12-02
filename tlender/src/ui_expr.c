// Text typed into number fields, as in Blender: math with units ("2*3", "1m + 30cm", "90/4", "sqrt(2)") in every
// drag field and slider (ImGui's TempInputScalar calls tl_imgui_temp_input_apply, cimconfig.h), and "#expr" quick
// drivers ("#frame", "#sin(frame / 10)") on the fields of animatable channels: the expression waits for the
// channel's menu helper drawn right after the field (ui_channel_menu) to make the driver.
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "num_expr.h"
#include "ui.h"

static struct {
    int frame;          // the ImGui frame it was typed in (-1: nothing pending)
    char expr[256];
    float cx, cy;       // the center of the field component it was typed in
} s_drv = { -1, "", 0, 0 };

int tl_imgui_temp_input_apply(const char* buf, int data_type, void* p_data, const char* format, float x0, float y0,
                              float x1, float y1) {
    App* app = ui_app();
    const char* expr = NULL;
    if (num_expr_is_driver(buf, &expr)) {
        s_drv.frame = igGetFrameCount();
        snprintf(s_drv.expr, sizeof s_drv.expr, "%s", expr);
        s_drv.cx = (x0 + x1) * 0.5f;
        s_drv.cy = (y0 + y1) * 0.5f;
        return 0; // the value stays: the driver (made after the field) sets it
    }
    double v = 0.0;
    char err[200] = "";
    float frame = app ? (float)app->scene.frame_current : 1.0f;
    if (!num_expr_eval(buf, num_unit_from_format(format), frame, &v, err, sizeof err)) {
        if (app) app_set_status(app, "%s: %s", TR("Conta inválida"), err);
        return 0;
    }
    if (v != v) { // sqrt(-1), 0 * inf: the value stays (a float field takes a huge value as its largest, past the slider)
        if (app) app_set_status(app, "%s: %s", TR("Conta inválida"), TR("o resultado não é um número"));
        return 0;
    }
    switch (data_type) {
    case ImGuiDataType_Float: *(float*)p_data = (float)fmax(-FLT_MAX, fmin(FLT_MAX, v)); break;
    case ImGuiDataType_Double: *(double*)p_data = v; break;
    case ImGuiDataType_S8: *(signed char*)p_data = (signed char)fmax(-128.0, fmin(127.0, round(v))); break;
    case ImGuiDataType_U8: *(unsigned char*)p_data = (unsigned char)fmax(0.0, fmin(255.0, round(v))); break;
    case ImGuiDataType_S16: *(short*)p_data = (short)fmax(-32768.0, fmin(32767.0, round(v))); break;
    case ImGuiDataType_U16: *(unsigned short*)p_data = (unsigned short)fmax(0.0, fmin(65535.0, round(v))); break;
    case ImGuiDataType_S32: *(int*)p_data = (int)fmax(-2147483648.0, fmin(2147483647.0, round(v))); break;
    case ImGuiDataType_U32: *(unsigned int*)p_data = (unsigned int)fmax(0.0, fmin(4294967295.0, round(v))); break;
    case ImGuiDataType_S64: *(long long*)p_data = (long long)round(v); break;
    case ImGuiDataType_U64: *(unsigned long long*)p_data = (unsigned long long)fmax(0.0, round(v)); break;
    default: return -1;
    }
    return 1;
}

void ui_expr_channel(App* app, int object, const char* bone, int ch0, int n, const char* prop) {
    if (s_drv.frame != igGetFrameCount() || !app || object < 0 || object >= app->scene.object_count) return;
    ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
    if (s_drv.cx < mn.x - 1.0f || s_drv.cx > mx.x + 1.0f || s_drv.cy < mn.y - 1.0f || s_drv.cy > mx.y + 1.0f) return;
    s_drv.frame = -1;
    int k = 0;
    float w = (mx.x - mn.x) / (float)(n > 0 ? n : 1);
    if (n > 1 && w > 0.0f) k = (int)((s_drv.cx - mn.x) / w);
    if (k < 0) k = 0;
    if (k >= n) k = n - 1;
    int ch = ch0 == CH_ROT_W && n == 4 ? (k == 0 ? CH_ROT_W : CH_ROT_X + k - 1) : ch0 + k;
    // the expression must compile (the field keeps its value otherwise, with the error)
    DriverExpr e;
    char err[160];
    if (!s_drv.expr[0] || !driver_expr_compile(s_drv.expr, NULL, 0, &e, err, (int)sizeof err)) {
        app_set_status(app, "%s: %s", TR("Driver inválido"), s_drv.expr[0] ? err : TR("Expressão vazia"));
        return;
    }
    Scene* s = &app->scene;
    int d = rig_driver_add(s, object, bone, ch, prop);
    if (d < 0) {
        app_set_status(app, "%s", TR("Não deu para criar o driver"));
        return;
    }
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "%s", s_drv.expr);
    dr->var_count = 0; // Blender's quick driver: the expression alone (frame and the math)
    dr->enabled = true;
    rig_touch(s);
    scene_update_world(s);
    app_anim_changed(app);
    undo_push(app, N_("Adicionar driver"));
    char lbl[160];
    rig_channel_label(s, object, bone, ch, prop, lbl, (int)sizeof lbl);
    app_set_status(app, TR("Driver em %s: %s"), lbl, s_drv.expr);
}

bool ui_expr_pending_here(void) {
    if (s_drv.frame != igGetFrameCount()) return false;
    ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
    return s_drv.cx >= mn.x - 1.0f && s_drv.cx <= mx.x + 1.0f && s_drv.cy >= mn.y - 1.0f && s_drv.cy <= mx.y + 1.0f;
}

bool ui_expr_take(int n, char* expr, size_t cap, int* comp) {
    if (!ui_expr_pending_here()) return false;
    ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
    s_drv.frame = -1;
    float w = (mx.x - mn.x) / (float)(n > 0 ? n : 1);
    int k = n > 1 && w > 0.0f ? (int)((s_drv.cx - mn.x) / w) : 0;
    *comp = k < 0 ? 0 : (k >= n ? (n > 0 ? n - 1 : 0) : k);
    snprintf(expr, cap, "%s", s_drv.expr);
    return true;
}

void ui_expr_end_frame(App* app) {
    if (s_drv.frame < 0 || s_drv.frame == igGetFrameCount()) return;
    s_drv.frame = -1; // typed in a field no channel claimed
    if (app) app_set_status(app, "%s", TR("Este campo não pode ter driver (#): só os animáveis"));
}
