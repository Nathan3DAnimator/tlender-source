// The save notice (suggestion #165): after Ctrl+S / Save As a pill with a check mark (or a red cross when the save
// failed) rises at the bottom of the window, holds and fades. The status bar line ("Salvo: <path>") stays as before.
#include <math.h>
#include <stdio.h>

#include "ui.h"

#define TOAST_IN 0.12
#define TOAST_HOLD 1.6
#define TOAST_OUT 0.6

static uint32_t rgba(float r, float g, float b, float a) {
    return igGetColorU32_Vec4((ImVec4_c){ r, g, b, a });
}

void ui_save_toast_draw(App* app) {
    if (app->save_toast_at <= 0.0 || !app->save_toast[0]) return;
    double t = igGetTime() - app->save_toast_at;
    double hold = app->save_toast_error ? TOAST_HOLD * 2.0 : TOAST_HOLD; // an error stays longer
    if (t < 0.0 || t > TOAST_IN + hold + TOAST_OUT) {
        if (t > 0.0) app->save_toast_at = 0.0;
        return;
    }
    float a = 1.0f, rise = 0.0f;
    if (t < TOAST_IN) {
        a = (float)(t / TOAST_IN);
        rise = 1.0f - a;
    } else if (t > TOAST_IN + hold) {
        a = 1.0f - (float)((t - TOAST_IN - hold) / TOAST_OUT);
    }
    a = a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a;

    ImGuiViewport* vp = igGetMainViewport();
    float sc = app->ui_scale > 0.0f ? app->ui_scale : 1.0f;
    float fs = igGetFontSize() * 1.15f;
    ImVec2_c ts = igCalcTextSize(app->save_toast, NULL, false, -1.0f);
    ts.x *= 1.15f, ts.y *= 1.15f;
    float icon = fs * 0.95f, pad_x = 14.0f * sc, pad_y = 8.0f * sc, gap = 8.0f * sc;
    float w = pad_x * 2.0f + icon + gap + ts.x, h = pad_y * 2.0f + (ts.y > icon ? ts.y : icon);
    float max_w = vp->Size.x - 32.0f * sc;
    if (w > max_w) w = max_w;
    float x0 = vp->Pos.x + (vp->Size.x - w) * 0.5f;
    float y1 = vp->Pos.y + vp->Size.y - igGetFrameHeight() * 2.6f + rise * 12.0f * sc;
    float y0 = y1 - h;

    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(vp);
    bool err = app->save_toast_error;
    ImDrawList_AddRectFilled(dl, V2(x0 + 2 * sc, y0 + 3 * sc), V2(x0 + w + 2 * sc, y1 + 3 * sc), rgba(0, 0, 0, 0.35f * a),
                             h * 0.5f, 0); // shadow
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y1),
                             err ? rgba(0.32f, 0.10f, 0.10f, 0.96f * a) : rgba(0.13f, 0.15f, 0.14f, 0.96f * a), h * 0.5f, 0);
    ImDrawList_AddRect(dl, V2(x0, y0), V2(x0 + w, y1),
                       err ? rgba(0.95f, 0.35f, 0.30f, a) : rgba(0.35f, 0.80f, 0.45f, a), h * 0.5f, 1.5f * sc, 0);

    // the mark: a check (saved) or a cross (failed), in a circle
    float cx = x0 + pad_x + icon * 0.5f, cy = (y0 + y1) * 0.5f, r = icon * 0.5f;
    uint32_t mc = err ? rgba(0.95f, 0.35f, 0.30f, a) : rgba(0.35f, 0.80f, 0.45f, a);
    ImDrawList_AddCircleFilled(dl, V2(cx, cy), r, mc, 24);
    uint32_t ink = rgba(0.08f, 0.08f, 0.08f, a);
    float th = 2.2f * sc;
    if (err) {
        float k = r * 0.45f;
        ImDrawList_AddLine(dl, V2(cx - k, cy - k), V2(cx + k, cy + k), ink, th);
        ImDrawList_AddLine(dl, V2(cx - k, cy + k), V2(cx + k, cy - k), ink, th);
    } else {
        // drawn in over the first 0.3 s, like a stroke
        float p = (float)(t / 0.3);
        p = p > 1.0f ? 1.0f : p;
        ImVec2_c pa = V2(cx - r * 0.48f, cy + r * 0.02f), pb = V2(cx - r * 0.12f, cy + r * 0.38f),
                 pc = V2(cx + r * 0.50f, cy - r * 0.34f);
        float s1 = p < 0.4f ? p / 0.4f : 1.0f;
        ImDrawList_AddLine(dl, pa, V2(pa.x + (pb.x - pa.x) * s1, pa.y + (pb.y - pa.y) * s1), ink, th);
        if (p > 0.4f) {
            float s2 = (p - 0.4f) / 0.6f;
            ImDrawList_AddLine(dl, pb, V2(pb.x + (pc.x - pb.x) * s2, pb.y + (pc.y - pb.y) * s2), ink, th);
        }
    }

    float tx = cx + r + gap, ty = cy - ts.y * 0.5f;
    ImVec4_c clip = { x0, y0, x0 + w - pad_x * 0.5f, y1 };
    ImDrawList_AddText_FontPtr(dl, igGetFont(), fs, V2(tx, ty), rgba(0.95f, 0.96f, 0.95f, a), app->save_toast, NULL, 0.0f,
                               &clip);
}
