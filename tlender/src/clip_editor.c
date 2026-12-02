// Movie Clip Editor (Blender's Clip Editor in Tracking mode): the clip's frame at the scene frame with its trackers
// (pattern, search area, the path before and after, the reprojected 3D point of a solved track), the tracking and solve
// operators in the header and in the side panel (N). Click selects a tracker (Shift adds), Ctrl+click adds one, a drag
// moves the selected trackers (a keyframe marker on this frame), a drag on the empty frame or B is a box selection;
// the wheel zooms at the mouse, the middle button pans, Home frames the clip. Ctrl+T / Ctrl+Shift+T track the
// selection forward / backward, Alt+arrows one frame. "Tudo automático" runs the whole chain (app_tracking.c).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_tracking.h"
#include "mask.h"
#include "movieclip.h"
#include "platform.h"
#include "render_layers.h"
#include "track_recon.h"
#include "track_scene.h"
#include "track_solve.h"
#include "ui.h"
#include "ui_keyplane.h"
#include "viewtex.h"

typedef struct ClipView {
    int area;
    float cx, cy; // clip pixel (y down) at the canvas center
    float zoom;   // screen pixels per clip pixel; 0: frame the clip on the next draw
    bool show_search, show_path, show_bundles, show_names, show_stab;
    bool show_error_graph; // the strip with the solve's error per frame under the frame (B2)
    int in_f, out_f;       // the In-Out stretch (clip frames; 0: the whole clip) of Exclude / Include
    float hide_px;         // the limit of "Excluir pontos acima do limite"
    bool graph_marking;    // Shift+drag on the graph marks In-Out
    int graph_press;
    SidePanelState side;
    TlImage frame;        // the frame shown (sRGB 8 bits, bottom row first), refreshed when the frame changes
    char key[64];
    uint32_t clip_rev;
    int shown_frame;
    const void* shown_clip;
    const void* framed_clip; // a new clip (or another one) is framed on its first draw
} ClipView;

#define CLIP_MAX_VIEWS 16
static ClipView s_views[CLIP_MAX_VIEWS];
static int s_view_count;
static float s_ox, s_oy, s_w, s_h;

// drags: 0 none, 1 moving markers, 2 box selection
static int s_drag;
static ImVec2_c s_press;
static bool s_drag_moved;
static int s_drag_area;

enum { TAB_TRACK = 0, TAB_CAMERA, TAB_SOLVE, TAB_SCENE };

static ClipView* view_for(int area) {
    for (int i = 0; i < s_view_count; i++)
        if (s_views[i].area == area) return &s_views[i];
    int i = s_view_count < CLIP_MAX_VIEWS ? s_view_count++ : CLIP_MAX_VIEWS - 1;
    ClipView* v = &s_views[i];
    image_data_free(&v->frame);
    memset(v, 0, sizeof *v);
    v->area = area;
    v->show_search = v->show_path = v->show_bundles = v->show_error_graph = true;
    v->hide_px = 1.0f;
    v->side.open = true;
    v->shown_frame = -1;
    snprintf(v->key, sizeof v->key, "clipview:%d", area);
    snprintf(v->frame.path, sizeof v->frame.path, "%s", v->key);
    return v;
}

static float to_x(const ClipView* v, float px) { return s_ox + s_w * 0.5f + (px - v->cx) * v->zoom; }
static float to_y(const ClipView* v, float py) { return s_oy + s_h * 0.5f + (py - v->cy) * v->zoom; }
static float to_px(const ClipView* v, float x) { return v->cx + (x - s_ox - s_w * 0.5f) / v->zoom; }
static float to_py(const ClipView* v, float y) { return v->cy + (y - s_oy - s_h * 0.5f) / v->zoom; }

static void frame_clip(ClipView* v, const MovieClip* c) {
    float w = c && c->width > 0 ? (float)c->width : 1920.0f, h = c && c->height > 0 ? (float)c->height : 1080.0f;
    v->cx = w * 0.5f, v->cy = h * 0.5f;
    v->zoom = fminf((s_w - 20) / w, (s_h - 20) / h);
    if (v->zoom <= 1e-4f) v->zoom = 0.1f;
}

static void zoom_at(ClipView* v, float f, float mx, float my) {
    float px = to_px(v, mx), py = to_py(v, my);
    v->zoom = fminf(fmaxf(v->zoom * f, 0.02f), 64.0f);
    v->cx = px - (mx - s_ox - s_w * 0.5f) / v->zoom;
    v->cy = py - (my - s_oy - s_h * 0.5f) / v->zoom;
}

// linear -> sRGB 8 bits (the frames come linear from the cache)
static uint8_t lin_to_srgb8(float v) {
    static uint8_t lut[4097];
    static bool ready;
    if (!ready) {
        for (int i = 0; i <= 4096; i++) {
            float x = (float)i / 4096.0f;
            float s = x <= 0.0031308f ? 12.92f * x : 1.055f * powf(x, 1.0f / 2.4f) - 0.055f;
            lut[i] = (uint8_t)fminf(255.0f, s * 255.0f + 0.5f);
        }
        ready = true;
    }
    int i = (int)(v * 4096.0f + 0.5f);
    return lut[i < 0 ? 0 : i > 4096 ? 4096 : i];
}

// The frame shown, made from the cached linear frame when the frame or the clip changes
static bool refresh_frame(ClipView* v, MovieClip* c, int f) {
    if (v->frame.texels && v->shown_frame == f && v->shown_clip == (const void*)c && v->frame.width == c->width) return true;
    int w = 0, h = 0;
    const float* lin = clip_linear_acquire(c, f, &w, &h);
    if (!lin || w <= 0 || h <= 0) {
        if (lin) clip_linear_release(c, lin);
        return v->frame.texels != NULL;
    }
    if (v->frame.width != w || v->frame.height != h || !v->frame.texels) {
        free(v->frame.texels);
        v->frame.texels = malloc(sizeof(uint32_t) * (size_t)w * h);
        v->frame.width = w, v->frame.height = h;
    }
    if (v->frame.texels) {
        for (int y = 0; y < h; y++) {
            const float* src = lin + (size_t)(h - 1 - y) * w * 3; // bottom row first
            uint32_t* dst = v->frame.texels + (size_t)y * w;
            for (int x = 0; x < w; x++)
                dst[x] = (uint32_t)lin_to_srgb8(src[x * 3]) | (uint32_t)lin_to_srgb8(src[x * 3 + 1]) << 8 |
                         (uint32_t)lin_to_srgb8(src[x * 3 + 2]) << 16 | 0xFF000000u;
        }
        v->frame.revision++;
    }
    clip_linear_release(c, lin);
    v->shown_frame = f;
    v->shown_clip = c;
    return v->frame.texels != NULL;
}

static bool header_menu(const char* label, const char* popup) {
    igAlignTextToFramePadding();
    bool open = igIsPopupOpen_Str(popup, 0);
    if (igSelectable_Bool(label, open, ImGuiSelectableFlags_NoAutoClosePopups, V2(igCalcTextSize(label, NULL, true, -1).x, 0)))
        igOpenPopup_Str(popup, ImGuiPopupFlags_None);
    ImVec2_c mn = igGetItemRectMin();
    igSetNextWindowPos(V2(mn.x, igGetItemRectMax().y + 2), ImGuiCond_Appearing, V2(0, 0));
    igSameLine(0, 10 * ui_s());
    return igBeginPopup(popup, 0);
}

static bool visible_track(const MovieClip* c, const MovieTrack* t) {
    return !(t->flags & TRACK_HIDDEN) && t->object == c->active_object;
}

static void select_all(MovieClip* c, int how) { // 0 deselect, 1 select, 2 invert
    for (int i = 0; i < c->track_count; i++) {
        MovieTrack* t = &c->tracks[i];
        if (!visible_track(c, t)) continue;
        bool sel = how == 2 ? !(t->flags & TRACK_SELECTED) : how == 1;
        t->flags = sel ? t->flags | TRACK_SELECTED : t->flags & ~TRACK_SELECTED;
    }
}

// The track whose marker on the frame is nearest the mouse (within the pattern or 12 px), or -1
static int pick_track(const ClipView* v, const MovieClip* c, int f, float mx, float my) {
    int best = -1;
    float bd = 12.0f * ui_s();
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (!visible_track(c, t)) continue;
        const TrackMarker* m = clip_track_marker_at(t, f);
        if (!m) continue;
        float px, py;
        clip_norm_to_px(c, m->pos, &px, &py);
        float sx = to_x(v, px), sy = to_y(v, py);
        float half = 0.5f * t->pattern_px * v->zoom;
        float d = hypotf(mx - sx, my - sy);
        if (fabsf(mx - sx) <= half && fabsf(my - sy) <= half) d = fminf(d, bd * 0.5f);
        if (d < bd) bd = d, best = i;
    }
    return best;
}

// The error bands of the RealScan: green under 0.5 px (the "cinema level" goal), cyan under 1, orange under 2, red.
static ImU32 err_color(float e) {
    return e < 0.5f ? COL32(80, 220, 100, 255) : e < 1.0f ? COL32(70, 200, 235, 255) : e < 2.0f ? COL32(245, 150, 50, 255)
                                                                                         : COL32(240, 70, 60, 255);
}

static void draw_track(ImDrawList* dl, const ClipView* v, const MovieClip* c, const MovieTrack* t, int f, bool active) {
    const TrackMarker* m = clip_track_marker_at(t, f);
    if (!m) return;
    bool sel = (t->flags & TRACK_SELECTED) != 0;
    bool exact = m->frame == f;
    bool disabled = (m->flags & MARKER_DISABLED) != 0;
    // Blender's colors: selected tracks yellow-orange, the active one white; tracked markers dimmer than keyframes
    ImU32 col = active ? COL32(255, 255, 255, 255) : sel ? COL32(255, 170, 40, 255) : COL32(230, 230, 230, 200);
    if (t->flags & TRACK_LOCKED) col = COL32(200, 80, 80, 230);
    if (!exact || disabled) col = (col & 0x00FFFFFF) | 0x70000000;
    float px, py;
    clip_norm_to_px(c, m->pos, &px, &py);
    float sx = to_x(v, px), sy = to_y(v, py);
    // pattern
    ImVec2_c q[4];
    for (int k = 0; k < 4; k++) {
        float n[2] = { m->pos[0] + m->corners[k][0], m->pos[1] + m->corners[k][1] }, cx, cy;
        clip_norm_to_px(c, n, &cx, &cy);
        q[k] = V2(to_x(v, cx), to_y(v, cy));
    }
    float th = sel ? 1.6f : 1.0f;
    ImDrawList_AddPolyline(dl, q, 4, col, th, ImDrawFlags_Closed);
    if (v->show_search && sel) {
        float hs = 0.5f * t->search_px * v->zoom;
        ImDrawList_AddRect(dl, V2(sx - hs, sy - hs), V2(sx + hs, sy + hs), (col & 0x00FFFFFF) | 0x60000000, 0, 1.0f, 0);
    }
    float cs = 4.0f * ui_s();
    ImDrawList_AddLine(dl, V2(sx - cs, sy), V2(sx + cs, sy), col, 1.0f);
    ImDrawList_AddLine(dl, V2(sx, sy - cs), V2(sx, sy + cs), col, 1.0f);
    // path: 20 frames each way (red before, blue after, as Blender's)
    if (v->show_path && sel) {
        for (int dir = -1; dir <= 1; dir += 2) {
            ImVec2_c prev = V2(sx, sy);
            for (int k = 1; k <= 20; k++) {
                const TrackMarker* pm = clip_track_marker_c(t, f + dir * k);
                if (!pm || (pm->flags & MARKER_DISABLED)) break;
                float ppx, ppy;
                clip_norm_to_px(c, pm->pos, &ppx, &ppy);
                ImVec2_c p = V2(to_x(v, ppx), to_y(v, ppy));
                ImU32 pc = dir < 0 ? COL32(255, 60, 60, (int)(220 - k * 9)) : COL32(70, 140, 255, (int)(220 - k * 9));
                ImDrawList_AddLine(dl, prev, p, pc, 1.2f);
                prev = p;
            }
        }
    }
    // the reconstructed point projected on the frame: shows the track's error (green near, red far)
    if (v->show_bundles && (t->flags & TRACK_HAS_BUNDLE)) {
        float bx, by;
        if (track_project(c, t->object, f, t->bundle, &bx, &by)) {
            float e = hypotf(bx - px, by - py);
            ImU32 bc = err_color(e);
            ImDrawList_AddCircleFilled(dl, V2(to_x(v, bx), to_y(v, by)), 2.5f * ui_s(), bc, 8);
            if (e > 0.5f) ImDrawList_AddLine(dl, V2(sx, sy), V2(to_x(v, bx), to_y(v, by)), bc, 1.0f);
        }
    }
    if (v->show_names || active) {
        float hp = 0.5f * t->pattern_px * v->zoom;
        ImDrawList_AddText_Vec2(dl, V2(sx + hp + 3, sy - hp - igGetTextLineHeight()), col, t->name, NULL);
    }
}

// --- Side panel ----------------------------------------------------------------------------------------------------

static const char* const k_motions[TRACK_MOTION_COUNT] = { N_("Perspectiva"), N_("Afim"), N_("Loc, rot e escala"),
                                                           N_("Loc e escala"), N_("Loc e rot"), N_("Loc") };

static void combo_motion(const char* label, uint8_t* motion) {
    int m = *motion < TRACK_MOTION_COUNT ? *motion : TRACK_MOTION_LOC;
    igSetNextItemWidth(-1);
    if (igBeginCombo(label, TR(k_motions[m]), 0)) {
        for (int i = 0; i < TRACK_MOTION_COUNT; i++)
            if (igSelectable_Bool(TR(k_motions[i]), i == m, 0, V2(0, 0))) *motion = (uint8_t)i;
        igEndCombo();
    }
}

static void tab_track(App* app, MovieClip* c) {
    float bw = -1;
    if (ui_panel_begin("clip_track_ops", TR("Rastrear"), true, NULL)) {
        if (ui_button(TR("Rastreamento automático"), ICON_TRACK_AUTO, bw)) app_track_auto(app);
        igSetItemTooltip("%s", TR("Detecta pontos e rastreia o clipe inteiro, repondo os que se perdem"));
        if (ui_button(TR("Para a frente"), ICON_TRACKER, (igGetContentRegionAvail().x - 4) * 0.5f)) app_track_markers(app, 1, false);
        igSameLine(0, 4);
        if (ui_button(TR("Para trás"), ICON_TRACKER, -1)) app_track_markers(app, -1, false);
        if (ui_button(TR("Detectar pontos"), ICON_NONE, bw)) app_track_detect(app);
        ui_prop_check(TR("Rastreio denso"), &c->detect_dense);
        igSetItemTooltip("%s", TR("Milhares de pontos pequenos rastreados de quadro a quadro, com ida e volta e âncora contra a deriva (como o RealScan): câmera mais precisa; o solve demora mais"));
        ui_prop_int(TR("Pontos"), &c->detect_count, 1, 8, 2000, "%d");
        ui_prop_float(TR("Distância mínima"), &c->detect_min_distance, 1, 4, 400, "%.0f px");
        ui_prop_float(TR("Limiar"), &c->detect_threshold, 0.001f, 0.001f, 1.0f, "%.3f");
    }
    ui_panel_end();
    if (ui_panel_begin("clip_track_defaults", TR("Novos trackers"), false, NULL)) {
        combo_motion("##defmotion", &c->default_motion);
        ui_prop_float(TR("Padrão"), &c->default_pattern_px, 1, 5, 301, "%.0f px");
        ui_prop_float(TR("Área de busca"), &c->default_search_px, 1, 9, 801, "%.0f px");
        ui_prop_float(TR("Correlação mínima"), &c->default_min_correlation, 0.005f, 0, 1, "%.3f");
        ui_prop_check(TR("Pré-passe"), &c->default_prepass);
        ui_prop_check(TR("Normalizar"), &c->default_normalize);
        ui_prop_int(TR("Limite de quadros"), &c->frames_limit, 1, 0, 100000, "%d");
    }
    ui_panel_end();
    MovieTrack* t = c->active_track >= 0 && c->active_track < c->track_count ? &c->tracks[c->active_track] : NULL;
    if (t && ui_panel_begin("clip_track_active", TR("Tracker ativo"), true, NULL)) {
        igSetNextItemWidth(-1);
        igInputText("##tname", t->name, sizeof t->name, 0, NULL, NULL);
        combo_motion("##tmotion", &t->motion);
        ui_prop_float(TR("Padrão"), &t->pattern_px, 1, 5, 301, "%.0f px");
        ui_prop_float(TR("Área de busca"), &t->search_px, 1, 9, 801, "%.0f px");
        ui_prop_float(TR("Correlação mínima"), &t->min_correlation, 0.005f, 0, 1, "%.3f");
        ui_prop_float(TR("Peso"), &t->weight, 0.01f, 0, 1, "%.2f");
        int first = 0, last = 0;
        if (clip_track_range(t, &first, &last)) igText(TR("Quadros %d a %d"), first, last);
        if (t->flags & TRACK_HAS_BUNDLE) igText(TR("Erro médio: %.3f px"), t->error);
    }
    if (t) ui_panel_end();
}

static void tab_camera(App* app, MovieClip* c) {
    (void)app;
    if (ui_panel_begin("clip_cam", TR("Câmera"), true, NULL)) {
        ui_prop_float(TR("Sensor"), &c->camera.sensor_mm, 0.1f, 1, 200, "%.2f mm");
        ui_prop_float(TR("Distância focal"), &c->camera.focal_mm, 0.1f, 0, 5000, "%.2f mm");
        igTextDisabled("%s", TR("0 mm: desconhecida (o solver procura)"));
        ui_prop_float(TR("Centro óptico X"), &c->camera.principal[0], 0.5f, -1, 100000, "%.1f px");
        ui_prop_float(TR("Centro óptico Y"), &c->camera.principal[1], 0.5f, -1, 100000, "%.1f px");
        ui_prop_float(TR("Proporção do pixel"), &c->camera.pixel_aspect, 0.001f, 0.1f, 10, "%.3f");
    }
    ui_panel_end();
    if (ui_panel_begin("clip_lens", TR("Lente"), true, NULL)) {
        static const char* const models[3] = { N_("Polinomial"), N_("Divisão"), N_("Brown") };
        int m = c->camera.model >= 0 && c->camera.model < 3 ? c->camera.model : 0;
        igSetNextItemWidth(-1);
        if (igBeginCombo("##lensmodel", TR(models[m]), 0)) {
            for (int i = 0; i < 3; i++)
                if (igSelectable_Bool(TR(models[i]), i == m, 0, V2(0, 0))) c->camera.model = i;
            igEndCombo();
        }
        ui_prop_float("K1", &c->camera.k[0], 0.001f, -2, 2, "%.4f");
        ui_prop_float("K2", &c->camera.k[1], 0.001f, -2, 2, "%.4f");
        ui_prop_float("K3", &c->camera.k[2], 0.001f, -2, 2, "%.4f");
    }
    ui_panel_end();
}

static void in_out_defaults(ClipView* v, const MovieClip* c) {
    if (v->in_f < 1 || v->in_f > c->frames) v->in_f = 1;
    if (v->out_f < 1 || v->out_f > c->frames) v->out_f = c->frames;
}

// The quality of the solve (B2, as the RealScan's): the In-Out stretch left out of / put back into the solve, the points
// above a limit hidden and solved again, the worst frames.
static void panel_quality(App* app, ClipView* v, MovieClip* c) {
    if (!ui_panel_begin("clip_quality", TR("Qualidade da solução"), true, NULL)) {
        ui_panel_end();
        return;
    }
    in_out_defaults(v, c);
    int f = app_clip_frame(app, c);
    const TrackObject* o = &c->objects[c->active_object];
    if (o->cam_count) {
        int worst = -1, over = 0;
        float we = -1;
        for (int i = 0; i < o->cam_count; i++) {
            if (o->cams[i].error > we) we = o->cams[i].error, worst = o->cams[i].frame;
            over += o->cams[i].error >= 0.5f;
        }
        igText(TR("Pior quadro: %d (%.3f px)"), worst, we);
        igText(TR("Quadros acima de 0,5 px: %d de %d"), over, o->cam_count);
    }
    ui_prop_int(TR("In"), &v->in_f, 1, 1, c->frames > 0 ? c->frames : 1, "%d");
    ui_prop_int(TR("Out"), &v->out_f, 1, 1, c->frames > 0 ? c->frames : 1, "%d");
    float hw = (igGetContentRegionAvail().x - 4) * 0.5f;
    if (ui_button(TR("In no quadro"), ICON_NONE, hw)) v->in_f = f;
    igSameLine(0, 4);
    if (ui_button(TR("Out no quadro"), ICON_NONE, -1)) v->out_f = f;
    igTextDisabled("%s", TR("Shift+arrastar no gráfico do erro também marca"));
    if (ui_button(TR("Excluir trecho In-Out"), ICON_NONE, hw)) app_track_exclude_range(app, v->in_f, v->out_f, true);
    igSetItemTooltip("%s", TR("Os quadros do trecho ficam fora da solução (a câmera passa por eles interpolada); depois resolva de novo"));
    igSameLine(0, 4);
    if (ui_button(TR("Incluir trecho In-Out"), ICON_NONE, -1)) app_track_exclude_range(app, v->in_f, v->out_f, false);
    if (c->excl_count) {
        char ranges[160];
        track_ranges_text((const int(*)[2])c->excl, c->excl_count, ranges, sizeof ranges);
        igPushStyleColor_U32(ImGuiCol_Text, COL32(230, 110, 110, 255));
        igTextWrapped(TR("Fora da solução: %s"), ranges);
        igPopStyleColor(1);
        if (ui_button(TR("Incluir todos os quadros"), ICON_NONE, -1)) app_track_exclude_clear(app);
    }
    igSeparator();
    ui_prop_float(TR("Limite"), &v->hide_px, 0.05f, 0.1f, 20.0f, "%.2f px");
    if (ui_button(TR("Excluir pontos acima do limite"), ICON_TRACK_SOLVE, -1)) app_track_hide_above(app, v->hide_px);
    igSetItemTooltip("%s", TR("Oculta os trackers com erro médio acima do limite e resolve de novo (Alt+H os mostra)"));
    ui_panel_end();
}

static void tab_solve(App* app, MovieClip* c) {
    TrackObject* o = &c->objects[c->active_object];
    if (ui_panel_begin("clip_solve", TR("Resolver"), true, NULL)) {
        if (ui_button(c->active_object ? TR("Resolver o objeto") : TR("Resolver a câmera"), ICON_TRACK_SOLVE, -1))
            app_track_solve(app);
        if (o->cam_count) {
            igText(TR("Erro médio: %.3f px"), o->error);
            igText(TR("%d quadros resolvidos"), o->cam_count);
            if (!c->active_object) igText(TR("Distância focal: %.2f mm"), c->camera.focal_mm);
            ImU32 col = o->error < 0.5f ? COL32(90, 210, 100, 255) : o->error < 1.0f ? COL32(230, 200, 60, 255)
                                                                                  : COL32(240, 90, 70, 255);
            igPushStyleColor_U32(ImGuiCol_Text, col);
            igTextUnformatted(o->error < 0.5f ? TR("Solução boa") : o->error < 1.0f ? TR("Solução aceitável")
                                                                                     : TR("Erro alto: limpe trackers ruins"),
                              NULL);
            igPopStyleColor(1);
            // a camera that only turns: no parallax, and maybe no focal length measured (the clip keeps its own)
            float turn = 0;
            bool tripod = track_object_tripod(c, c->active_object, &turn);
            if (tripod || o->focal_note) {
                igPushStyleColor_U32(ImGuiCol_Text, COL32(240, 150, 60, 255));
                if (tripod)
                    igTextWrapped(TR("Modo tripé: a câmera fica parada ou só gira (%.1f° de giro), sem paralaxe; os pontos não têm profundidade."),
                                  turn);
                if (o->focal_note == TRACK_FOCAL_TRIPOD)
                    igTextWrapped("%s", TR("A focal não pôde ser medida (giro pequeno demais): ficou a inicial. Informe a focal em Câmera."));
                else if (o->focal_note == TRACK_FOCAL_WEAK)
                    igTextWrapped("%s", TR("Paralaxe fraca: a focal ficou mal condicionada e não foi estimada (ficou a inicial). Informe a focal em Câmera."));
                igPopStyleColor(1);
            }
            // the frames left without a camera (the scene's camera holds still there)
            int ur[8][2];
            char why[160], ranges[128];
            int nu = track_unsolved_ranges(c, c->active_object, ur, 8, why, sizeof why);
            if (nu > 0) {
                track_ranges_text((const int(*)[2])ur, nu < 8 ? nu : 8, ranges, sizeof ranges);
                igPushStyleColor_U32(ImGuiCol_Text, COL32(240, 150, 60, 255));
                igTextWrapped(TR("Quadros sem solução: %s"), ranges);
                igPopStyleColor(1);
                igTextWrapped("%s", why);
            }
        } else {
            igTextDisabled("%s", TR("Ainda não resolvido"));
        }
    }
    ui_panel_end();
    if (ui_panel_begin("clip_orient", TR("Orientação"), true, NULL)) {
        if (ui_button(TR("Automática (chão e altura)"), ICON_NONE, -1)) app_track_orient(app, 0);
        float hw = (igGetContentRegionAvail().x - 4) * 0.5f;
        if (ui_button(TR("Chão"), ICON_NONE, hw)) app_track_orient(app, 1);
        igSetItemTooltip("%s", TR("3 ou mais trackers selecionados no chão"));
        igSameLine(0, 4);
        if (ui_button(TR("Origem"), ICON_NONE, -1)) app_track_orient(app, 2);
        if (ui_button(TR("Eixo X"), ICON_NONE, hw)) app_track_orient(app, 3);
        igSameLine(0, 4);
        if (ui_button(TR("Eixo Y"), ICON_NONE, -1)) app_track_orient(app, 4);
        if (ui_button(TR("Limpar a orientação"), ICON_NONE, -1)) app_track_orient(app, 5);
    }
    ui_panel_end();
    if (ui_panel_begin("clip_objects", TR("Objetos"), false, NULL)) {
        for (int i = 0; i < TL_TRACK_OBJECTS; i++) {
            if (!c->objects[i].used) continue;
            char lab[96];
            snprintf(lab, sizeof lab, "%s%s##tobj%d", c->objects[i].name, c->objects[i].cam_count ? " *" : "", i);
            if (igSelectable_Bool(lab, c->active_object == i, 0, V2(0, 0))) c->active_object = i;
        }
        if (ui_button(TR("Novo objeto"), ICON_NONE, -1)) {
            int ob = clip_object_add(c, TR("Objeto"));
            if (ob >= 0) {
                c->active_object = ob;
                undo_push(app, N_("Novo objeto de tracking"));
            }
        }
    }
    ui_panel_end();
}

static void tab_scene(App* app, MovieClip* c) {
    if (ui_panel_begin("clip_scene", TR("Cena"), true, NULL)) {
        if (ui_button(TR("Montar a cena"), ICON_OBJECT, -1)) app_track_setup_scene(app);
        igSetItemTooltip("%s", TR("Câmera com a solução, o clipe no fundo, resolução e quadros da cena"));
        if (ui_button(TR("Plano do chão (shadow catcher)"), ICON_NONE, -1)) app_track_ground(app);
        if (ui_button(TR("Reconstruir a cena"), ICON_TRACK_RECON, -1)) app_track_reconstruct(app);
        igSetItemTooltip("%s", TR("Malha densa das superfícies do vídeo, com as cores do vídeo"));
        if (ui_button(TR("Luz do vídeo"), ICON_LIGHT, -1)) app_track_light(app);
        igSetItemTooltip("%s", TR("Sol, céu (HDRI), grão e desfoque estimados do vídeo"));
        if (c && c->artake) {
            if (ui_button(TR("Cena do ARCore"), ICON_TRACK_RECON, -1)) app_track_arcore_scene(app);
            igSetItemTooltip("%s", TR("Da tomada do ARCore: o chão define a origem, o eixo para cima e os metros; o chão, as "
                                      "paredes e as mesas viram shadow catchers; a luz estimada vira um sol e o HDRI do mundo"));
        }
        if (ui_button(TR("Composição"), ICON_COMPOSITOR, -1)) app_track_composite(app);
        igSetItemTooltip("%s", TR("Camadas de render e a árvore do compositor que mistura o render com o clipe"));
    }
    ui_panel_end();
    ui_keyplane_panel(app); // the key's image plane in front of the camera and its areas (keyplane.h)
    if (ui_panel_begin("clip_recon", TR("Reconstrução"), false, NULL)) {
        ReconSettings* rs = app_track_recon_settings();
        const char* const qualities[RECON_QUALITY_COUNT] = { TR("Rascunho"), TR("Média"), TR("Alta"), TR("Máxima") };
        int q = rs->quality;
        if (ui_prop_combo(TR("Qualidade"), &q, qualities, RECON_QUALITY_COUNT)) recon_settings_quality(rs, q);
        ui_prop_int(TR("Quadros-chave"), &rs->keyframes, 1, 3, 128, "%d");
        igSetItemTooltip("%s", TR("Densidade: quantos quadros ganham um mapa de profundidade"));
        ui_prop_int(TR("Largura do mapa"), &rs->width, 8, 160, 1280, "%d px");
        ui_prop_int(TR("Planos de profundidade"), &rs->depth_planes, 4, 16, 256, "%d");
        ui_prop_int(TR("Vizinhos"), &rs->neighbors, 1, 1, 16, "%d");
        ui_prop_int(TR("Resolução da malha"), &rs->grid, 4, 32, 640, "%d");
        igSetItemTooltip("%s", TR("Células da grade de fusão no lado maior da cena"));
        ui_prop_int(TR("Suavização"), &rs->smooth, 1, 0, 20, "%d");
        ui_prop_int(TR("Fechar buracos"), &rs->fill_holes, 1, 0, 12, "%d");
        ui_prop_float(TR("Limpeza de ruído"), &rs->clean, 0.1f, 0, 50, "%.1f%%");
        igSetItemTooltip("%s", TR("Tira os pedaços soltos menores que esta parte da malha"));
        ui_prop_int(TR("Vistas que confirmam"), &rs->min_views, 1, 1, 8, "%d");
        ui_prop_float(TR("Correlação mínima"), &rs->min_ncc, 0.01f, 0, 1, "%.2f");
        ui_prop_check(TR("Cores do vídeo"), &rs->colors);
        ui_prop_check(TR("Shadow catcher"), &rs->catcher);
        if (c && c->artake) {
            ui_prop_check(TR("Profundidade do ARCore"), &rs->arcore_depth);
            igSetItemTooltip("%s", TR("A malha sai da profundidade que a tomada do ARCore gravou (métrica e densa onde o vídeo "
                                      "tem pouca textura) no lugar da estéreo do vídeo"));
        }
        if (ui_button(TR("Reconstruir a cena"), ICON_TRACK_RECON, -1)) app_track_reconstruct(app);
    }
    ui_panel_end();
    if (c->look.valid && ui_panel_begin("clip_look", TR("Aparência do vídeo"), true, NULL)) {
        igText(TR("Grão: %.4f"), (c->look.grain[0] + c->look.grain[1] + c->look.grain[2]) / 3.0f);
        igText(TR("Desfoque: %.2f px"), c->look.blur_px);
        igText(TR("Confiança do sol: %.0f%%"), c->look.sun_confidence * 100.0f);
    }
    if (c->look.valid) ui_panel_end();
    Scene* s = &app->scene;
    if (ui_panel_begin("clip_layers", TR("Camadas de render"), true, NULL)) {
        ViewLayers* vl = s->view_layers;
        if (!vl || vl->count == 0) {
            if (ui_button(TR("Criar as camadas"), ICON_RENDER_LAYERS, -1)) {
                vl = view_layers_ensure(s);
                if (vl) view_layers_tracking_presets(vl);
                undo_push(app, N_("Camadas de render"));
            }
        } else {
            static const char* const modes[4] = { N_("Tudo"), N_("Só os objetos"), N_("Só a sombra"), N_("Oclusão") };
            for (int i = 0; i < vl->count; i++) {
                ViewLayer* l = &vl->layers[i];
                char lab[96];
                int md = l->mode >= 0 && l->mode < 4 ? l->mode : 0;
                snprintf(lab, sizeof lab, "%s  (%s)##vl%d", l->name, TR(modes[md]), i);
                if (igSelectable_Bool(lab, vl->active == i, 0, V2(0, 0))) view_layer_set_active(s, i);
            }
            ViewLayer* l = &vl->layers[vl->active >= 0 && vl->active < vl->count ? vl->active : 0];
            int md = l->mode >= 0 && l->mode < 4 ? l->mode : 0;
            igSetNextItemWidth(-1);
            if (igBeginCombo("##vlmode", TR(modes[md]), 0)) {
                for (int k = 0; k < 4; k++)
                    if (igSelectable_Bool(TR(modes[k]), k == md, 0, V2(0, 0))) {
                        l->mode = k;
                        undo_push(app, N_("Camada de render"));
                    }
                igEndCombo();
            }
            igTextDisabled("%s", TR("Shadow catcher e holdout ficam na aba Objeto > Visibilidade"));
        }
    }
    ui_panel_end();
}

// --- Draw ----------------------------------------------------------------------------------------------------------

// The strip with the solve's error per frame (the RealScan's timeline): a bar per solved frame colored by the error
// bands, the 0.5 px goal, the stretches left out of the solve (dark red), the frames with no camera (a red tick), the
// In-Out stretch (orange) and the frame (white). A click / drag goes to the frame; Shift+drag marks In-Out.
static void error_graph(App* app, ClipView* v, MovieClip* c, int f, float x, float y, float w, float h) {
    ImDrawList* dl = igGetWindowDrawList();
    ImGuiIO* io = igGetIO_Nil();
    float sc = ui_s(), lab_w = 34 * sc, top = 4 * sc, bot = igGetTextLineHeight() + 4 * sc;
    float gx = x + lab_w, gw = w - lab_w - 6 * sc, gy = y + top, gh = h - top - bot;
    if (gw < 10 || gh < 6) return;
    int n = c->frames > 0 ? c->frames : 1;
    in_out_defaults(v, c);
    ImDrawList_AddRectFilled(dl, V2(x, y), V2(x + w, y + h), g_theme.node_bg, 0, 0);
    ImDrawList_AddRectFilled(dl, V2(gx, gy), V2(gx + gw, gy + gh), COL32(8, 12, 16, 255), 0, 0);
    const TrackObject* o = &c->objects[c->active_object];
    float emax = 2.0f;
    for (int i = 0; i < o->cam_count; i++) emax = fmaxf(emax, fminf(o->cams[i].error * 1.15f, 8.0f));
#define FX(fr) (gx + ((float)(fr) - 1.0f) / (float)n * gw)
    for (int e = 0; e < c->excl_count; e++)
        ImDrawList_AddRectFilled(dl, V2(FX(c->excl[e][0]), gy), V2(fmaxf(FX(c->excl[e][1] + 1), FX(c->excl[e][0]) + 1), gy + gh),
                                 COL32(80, 22, 26, 255), 0, 0);
    // In-Out
    float ix0 = FX(v->in_f), ix1 = FX(v->out_f + 1);
    ImDrawList_AddRectFilled(dl, V2(ix0, gy), V2(fmaxf(ix1, ix0 + 1), gy + 3 * sc), COL32(245, 150, 50, 255), 0, 0);
    ImDrawList_AddLine(dl, V2(ix0, gy), V2(ix0, gy + gh), COL32(200, 110, 30, 200), 1.0f);
    ImDrawList_AddLine(dl, V2(ix1, gy), V2(ix1, gy + gh), COL32(200, 110, 30, 200), 1.0f);
    // the goal and the scale
    float y05 = gy + gh - 0.5f / emax * gh, y1 = gy + gh - 1.0f / emax * gh;
    ImDrawList_AddLine(dl, V2(gx, y05), V2(gx + gw, y05), COL32(40, 130, 80, 255), 1.0f);
    ImDrawList_AddLine(dl, V2(gx, y1), V2(gx + gw, y1), COL32(50, 70, 80, 255), 1.0f);
    float th = igGetTextLineHeight();
    ImDrawList_AddText_Vec2(dl, V2(x + 2 * sc, y05 - th * 0.5f), COL32(80, 220, 100, 255), "0,5", NULL);
    ImDrawList_AddText_Vec2(dl, V2(x + 2 * sc, y1 - th * 0.5f), g_theme.text_dim, "1 px", NULL);
    // the bars (a solved frame) and the frames without a camera
    float bw = gw / (float)n;
    if (o->cam_count) {
        for (int i = 0; i < o->cam_count; i++) {
            const ReconCamera* rc = &o->cams[i];
            float bx0 = FX(rc->frame), e = fminf(rc->error, emax);
            ImDrawList_AddRectFilled(dl, V2(bx0, gy + gh - e / emax * gh), V2(bx0 + fmaxf(bw - (bw > 3 ? 1 : 0), 1.0f), gy + gh),
                                     err_color(rc->error), 0, 0);
        }
        for (int fr = 1; fr <= c->frames; fr++)
            if (!clip_object_camera(o, fr) && !clip_frame_excluded(c, fr))
                ImDrawList_AddRectFilled(dl, V2(FX(fr), gy + gh - 3 * sc), V2(FX(fr) + fmaxf(bw, 1.0f), gy + gh),
                                         COL32(240, 70, 60, 255), 0, 0);
    }
    float xn = FX(f) + bw * 0.5f;
    ImDrawList_AddLine(dl, V2(xn, gy - 2 * sc), V2(xn, gy + gh + 2 * sc), COL32(255, 255, 255, 255), 1.5f);
    char lab[256];
    if (o->cam_count)
        snprintf(lab, sizeof lab, TR("Erro por quadro (px)   In %d  Out %d   clique: vai ao quadro, Shift+arrastar: marca o trecho"),
                 v->in_f, v->out_f);
    else snprintf(lab, sizeof lab, "%s", TR("Erro por quadro: resolva a câmera para ver"));
    ImDrawList_AddText_Vec2(dl, V2(gx, gy + gh + 2 * sc), g_theme.text_dim, lab, NULL);
    // input
    igSetCursorScreenPos(V2(gx, y));
    igInvisibleButton("##errgraph", V2(gw, h - bot), ImGuiButtonFlags_MouseButtonLeft);
    int hf = (int)floorf((io->MousePos.x - gx) / gw * (float)n) + 1;
    hf = hf < 1 ? 1 : hf > n ? n : hf;
    if (igIsItemActivated()) {
        v->graph_marking = io->KeyShift;
        v->graph_press = hf;
    }
    if (igIsItemActive()) {
        if (v->graph_marking) {
            v->in_f = v->graph_press < hf ? v->graph_press : hf;
            v->out_f = v->graph_press < hf ? hf : v->graph_press;
        } else if (hf != f) {
            app_set_frame(app, clip_clip_to_scene_frame(c, hf));
        }
    }
    if (igIsItemHovered(0)) {
        const ReconCamera* rc = clip_object_camera(o, hf);
        if (rc) igSetTooltip(TR("Quadro %d: %.3f px"), hf, rc->error);
        else if (clip_frame_excluded(c, hf)) igSetTooltip(TR("Quadro %d: fora da solução"), hf);
        else if (o->cam_count) igSetTooltip(TR("Quadro %d: sem câmera"), hf);
    }
#undef FX
}

void clip_editor_draw(App* app, float x, float y, float w, float h) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Editor de clipe"), "clip_editor", x, y, w, h, wf | ImGuiWindowFlags_NoTitleBar)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    int area = ui_current_area();
    ClipView* v = view_for(area);
    TrackingData* td = app->scene.tracking;
    MovieClip* c = app_clip_active(app);
    int f = c ? app_clip_frame(app, c) : 1;

    // Header
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    if (header_menu(TR("Exibir"), "clip_view_menu")) {
        if (ui_menu_item(ICON_NONE, TR("Enquadrar o clipe"), KM_CLIP_FRAME_ALL, false, c != NULL)) v->zoom = 0;
        igSeparator();
        if (ui_menu_item_text(ICON_NONE, TR("Área de busca"), NULL, v->show_search, true)) v->show_search = !v->show_search;
        if (ui_menu_item_text(ICON_NONE, TR("Caminho"), NULL, v->show_path, true)) v->show_path = !v->show_path;
        if (ui_menu_item_text(ICON_NONE, TR("Pontos 3D"), NULL, v->show_bundles, true)) v->show_bundles = !v->show_bundles;
        if (ui_menu_item_text(ICON_NONE, TR("Nomes"), NULL, v->show_names, true)) v->show_names = !v->show_names;
        if (ui_menu_item_text(ICON_NONE, TR("Estabilização 2D"), NULL, v->show_stab, true)) v->show_stab = !v->show_stab;
        if (ui_menu_item_text(ICON_NONE, TR("Gráfico do erro"), NULL, v->show_error_graph, true))
            v->show_error_graph = !v->show_error_graph;
        igSeparator();
        if (ui_menu_item(ICON_NONE, TR("Painel lateral"), KM_CLIP_SIDEBAR, v->side.open, true)) v->side.open = !v->side.open;
        igEndPopup();
    }
    if (header_menu(TR("Clipe"), "clip_clip_menu")) {
        if (ui_menu_item(ICON_FILE_OPEN, TR("Abrir clipe..."), KM_CLIP_OPEN, false, true)) app_clip_open(app);
        if (ui_menu_item_text(ICON_NONE, TR("Definir os quadros da cena"), NULL, false, c != NULL)) {
            app_clip_set_scene_frames(app);
            undo_push(app, N_("Definir os quadros da cena"));
        }
        if (td && td->clip_count > 1) {
            igSeparator();
            for (int i = 0; i < td->clip_count; i++)
                if (ui_menu_item_text(ICON_CLIP, td->clips[i].name, NULL, td->active_clip == i, true)) td->active_clip = i;
        }
        igEndPopup();
    }
    if (header_menu(TR("Rastrear"), "clip_track_menu")) {
        bool ok = c != NULL;
        if (ui_menu_item(ICON_NONE, TR("Rastrear para a frente"), KM_CLIP_TRACK_FORWARD, false, ok)) app_track_markers(app, 1, false);
        if (ui_menu_item(ICON_NONE, TR("Rastrear para trás"), KM_CLIP_TRACK_BACKWARD, false, ok)) app_track_markers(app, -1, false);
        if (ui_menu_item(ICON_NONE, TR("Um quadro para a frente"), KM_CLIP_TRACK_STEP_FWD, false, ok)) app_track_markers(app, 1, true);
        if (ui_menu_item(ICON_NONE, TR("Um quadro para trás"), KM_CLIP_TRACK_STEP_BACK, false, ok)) app_track_markers(app, -1, true);
        igSeparator();
        if (ui_menu_item(ICON_TRACK_AUTO, TR("Rastreamento automático"), -1, false, ok)) app_track_auto(app);
        if (ui_menu_item(ICON_NONE, TR("Detectar pontos"), KM_CLIP_DETECT, false, ok)) app_track_detect(app);
        igSeparator();
        if (ui_menu_item(ICON_NONE, TR("Limpar o caminho depois"), KM_CLIP_CLEAR_AFTER, false, ok)) app_track_clear_path(app, 1);
        if (ui_menu_item(ICON_NONE, TR("Limpar o caminho antes"), KM_CLIP_CLEAR_BEFORE, false, ok)) app_track_clear_path(app, -1);
        if (ui_menu_item(ICON_NONE, TR("Juntar trackers"), KM_CLIP_JOIN, false, ok)) app_track_join(app);
        if (ui_menu_item(ICON_NONE, TR("Excluir trackers"), KM_CLIP_DELETE, false, ok)) app_track_delete_selected(app);
        igEndPopup();
    }
    if (header_menu(TR("Resolver"), "clip_solve_menu")) {
        bool ok = c != NULL;
        if (ui_menu_item(ICON_TRACK_SOLVE, TR("Resolver a câmera"), KM_CLIP_SOLVE, false, ok)) app_track_solve(app);
        if (ui_menu_item_text(ICON_NONE, TR("Orientar automaticamente"), NULL, false, ok)) app_track_orient(app, 0);
        igSeparator();
        if (ui_menu_item_text(ICON_OBJECT, TR("Montar a cena"), NULL, false, ok)) app_track_setup_scene(app);
        if (ui_menu_item_text(ICON_NONE, TR("Plano do chão (shadow catcher)"), NULL, false, ok)) app_track_ground(app);
        if (ui_menu_item_text(ICON_TRACK_RECON, TR("Reconstruir a cena"), NULL, false, ok)) app_track_reconstruct(app);
        if (ui_menu_item_text(ICON_LIGHT, TR("Luz do vídeo"), NULL, false, ok)) app_track_light(app);
        if (ui_menu_item_text(ICON_COMPOSITOR, TR("Composição"), NULL, false, ok)) app_track_composite(app);
        if (ui_menu_item_text(ICON_OBJECT, TR("Recorte -> plano na câmera"), NULL, false, app->scene.masks && app->scene.masks->count > 0))
            app_keyplane_from_mask(app);
        igEndPopup();
    }
    igSameLine(0, 12 * sc);
    if (!c) {
        if (ui_button(TR("Abrir clipe..."), ICON_FILE_OPEN, 0)) app_clip_open(app);
    } else if (app_track_bg_running(app)) {
        // the job in the background: its bar and a cancel (the corner notice has them too)
        float pr = 0;
        char step[96] = "";
        app_track_bg_progress(&pr, step, sizeof step);
        char over[128];
        snprintf(over, sizeof over, "%s  %.0f%%", step, pr >= 0 ? pr * 100.0f : 0.0f);
        igProgressBar(pr >= 0 ? pr : -1.0f * (float)igGetTime(), V2(320 * sc, 0), over);
        igSameLine(0, 6 * sc);
        if (ui_button(TR("Cancelar"), ICON_NONE, 0)) app_track_bg_request_cancel();
    } else {
        igPushStyleColor_U32(ImGuiCol_Button, g_theme.sel);
        igPushStyleColor_U32(ImGuiCol_ButtonHovered, g_theme.sel);
        igPushStyleColor_U32(ImGuiCol_Text, 0xFFFFFFFFu);
        bool all = ui_button(TR("Tudo automático"), ICON_TRACK_AUTO, 0);
        igPopStyleColor(3);
        if (all) app_track_everything(app);
        igSetItemTooltip("%s", TR("Rastreia, resolve a câmera, acha o chão, monta a cena, reconstrói o ambiente, estima a "
                                  "luz e prepara a composição (em segundo plano: o programa continua livre)"));
    }

    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 10 || avail.y < 10) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    float footer = igGetFrameHeight();
    float graph_h = c && v->show_error_graph && avail.y > 260 * sc ? 64 * sc : 0;
    ImVec2_c canvas = V2(avail.x, avail.y - footer - graph_h);
    igBeginChild_Str("##clipcanvas", canvas, ImGuiChildFlags_None,
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = igGetWindowDrawList();
    s_ox = c0.x, s_oy = c0.y, s_w = canvas.x, s_h = canvas.y;
    float x1 = s_ox + s_w, y1 = s_oy + s_h, mx = io->MousePos.x, my = io->MousePos.y;
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   mx >= s_ox && mx < x1 && my >= s_oy && my < y1;
    ImDrawList_AddRectFilled(dl, V2(s_ox, s_oy), V2(x1, y1), g_theme.node_bg, 0, 0);
    if (c != v->framed_clip) v->zoom = 0, v->framed_clip = c;
    if (v->zoom <= 0) frame_clip(v, c);
    if (c) {
        // the frame, moved by the 2D stabilization when it is shown
        float tx = 0, ty = 0, ang = 0, scl = 1;
        if (v->show_stab && c->stab.enabled) clip_stabilization(c, f, &tx, &ty, &ang, &scl);
        if (refresh_frame(v, c, f)) {
            VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &v->frame, NULL, NULL);
            if (set) {
                ImTextureRef_c ref;
                ref._TexData = NULL;
                ref._TexID = (ImTextureID)(uintptr_t)set;
                float cw = (float)c->width, ch = (float)c->height;
                if (ang == 0 && scl == 1) {
                    ImDrawList_AddImage(dl, ref, V2(to_x(v, tx), to_y(v, -ty)), V2(to_x(v, cw + tx), to_y(v, ch - ty)),
                                        V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255));
                } else { // rotated and scaled about the frame's center
                    float co = cosf(-ang) * scl, si = sinf(-ang) * scl, hcx = cw * 0.5f, hcy = ch * 0.5f;
                    ImVec2_c p[4];
                    float cx4[4] = { 0, cw, cw, 0 }, cy4[4] = { 0, 0, ch, ch };
                    for (int k = 0; k < 4; k++) {
                        float dx = cx4[k] - hcx, dy = cy4[k] - hcy;
                        p[k] = V2(to_x(v, hcx + co * dx - si * dy + tx), to_y(v, hcy + si * dx + co * dy - ty));
                    }
                    ImDrawList_AddImageQuad(dl, ref, p[0], p[1], p[2], p[3], V2(0, 1), V2(1, 1), V2(1, 0), V2(0, 0),
                                            COL32(255, 255, 255, 255));
                }
            }
        } else {
            const char* msg = TR("Não foi possível ler o quadro do clipe.");
            ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
            ImDrawList_AddText_Vec2(dl, V2(s_ox + (s_w - ts.x) * 0.5f, s_oy + s_h * 0.5f), g_theme.text_dim, msg, NULL);
        }
        ImDrawList_AddRect(dl, V2(to_x(v, 0), to_y(v, 0)), V2(to_x(v, (float)c->width), to_y(v, (float)c->height)),
                           COL32(0, 0, 0, 180), 0, 1.0f, 0);
        ImDrawList_PushClipRect(dl, V2(s_ox, s_oy), V2(x1, y1), true);
        for (int i = 0; i < c->track_count; i++)
            if (visible_track(c, &c->tracks[i]) && i != c->active_track) draw_track(dl, v, c, &c->tracks[i], f, false);
        if (c->active_track >= 0 && c->active_track < c->track_count && visible_track(c, &c->tracks[c->active_track]))
            draw_track(dl, v, c, &c->tracks[c->active_track], f, true);
        ImDrawList_PopClipRect(dl);
    } else {
        const char* msg = TR("Nenhum clipe: Clipe > Abrir clipe... (um vídeo ou uma sequência de imagens), ou solte o arquivo aqui.");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(s_ox + (s_w - ts.x) * 0.5f, s_oy + s_h * 0.5f - ts.y), g_theme.text_dim, msg, NULL);
    }

    // Input
    static UiNav2D s_nav;
    float ndx, ndy, nzoom, nax, nay;
    int nav = ui_nav2d(&s_nav, hovered, true, &ndx, &ndy, &nzoom, &nax, &nay);
    if (nav == UI_NAV_PAN) {
        v->cx -= ndx / v->zoom;
        v->cy -= ndy / v->zoom;
    } else if (nav == UI_NAV_ZOOM) {
        zoom_at(v, nzoom, nax, nay);
    }
    if (hovered && io->MouseWheel != 0.0f) zoom_at(v, powf(1.25f, io->MouseWheel), mx, my);
    bool keys = hovered && !io->WantTextInput && !ui_menu_open() && !app->keymap_capturing;
    if (keys) {
        if (input_action(app, KM_CLIP_FRAME_ALL)) v->zoom = 0;
        if (input_action(app, KM_CLIP_SIDEBAR)) v->side.open = !v->side.open;
        if (input_action(app, KM_CLIP_OPEN)) app_clip_open(app);
    }
    if (c && keys) {
        if (input_action(app, KM_CLIP_TRACK_FORWARD)) app_track_markers(app, 1, false);
        if (input_action(app, KM_CLIP_TRACK_BACKWARD)) app_track_markers(app, -1, false);
        if (input_action(app, KM_CLIP_TRACK_STEP_FWD)) app_track_markers(app, 1, true);
        if (input_action(app, KM_CLIP_TRACK_STEP_BACK)) app_track_markers(app, -1, true);
        if (input_action(app, KM_CLIP_SELECT_ALL)) select_all(c, 1);
        if (input_action(app, KM_CLIP_DESELECT_ALL)) select_all(c, 0);
        if (input_action(app, KM_CLIP_SELECT_INVERT)) select_all(c, 2);
        if (input_action(app, KM_CLIP_DELETE)) app_track_delete_selected(app);
        if (input_action(app, KM_CLIP_DETECT)) app_track_detect(app);
        if (input_action(app, KM_CLIP_SOLVE)) app_track_solve(app);
        if (input_action(app, KM_CLIP_JOIN)) app_track_join(app);
        if (input_action(app, KM_CLIP_CLEAR_AFTER)) app_track_clear_path(app, 1);
        if (input_action(app, KM_CLIP_CLEAR_BEFORE)) app_track_clear_path(app, -1);
        bool hide = input_action(app, KM_CLIP_HIDE), lock = input_action(app, KM_CLIP_LOCK);
        if (hide || lock) {
            for (int i = 0; i < c->track_count; i++)
                if (c->tracks[i].flags & TRACK_SELECTED) c->tracks[i].flags ^= hide ? TRACK_HIDDEN : TRACK_LOCKED;
            if (hide) select_all(c, 0);
            undo_push(app, hide ? N_("Ocultar trackers") : N_("Travar trackers"));
        }
        if (input_action(app, KM_CLIP_REVEAL)) {
            for (int i = 0; i < c->track_count; i++)
                if (c->tracks[i].flags & TRACK_HIDDEN) c->tracks[i].flags = (c->tracks[i].flags & ~TRACK_HIDDEN) | TRACK_SELECTED;
            undo_push(app, N_("Mostrar trackers"));
        }
        if (input_action(app, KM_CLIP_FRAME_SELECTED)) {
            float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f };
            for (int i = 0; i < c->track_count; i++) {
                const TrackMarker* m = (c->tracks[i].flags & TRACK_SELECTED) ? clip_track_marker_at(&c->tracks[i], f) : NULL;
                if (!m) continue;
                float px, py;
                clip_norm_to_px(c, m->pos, &px, &py);
                lo[0] = fminf(lo[0], px), lo[1] = fminf(lo[1], py), hi[0] = fmaxf(hi[0], px), hi[1] = fmaxf(hi[1], py);
            }
            if (hi[0] >= lo[0]) {
                v->cx = 0.5f * (lo[0] + hi[0]), v->cy = 0.5f * (lo[1] + hi[1]);
                float ext = fmaxf(fmaxf(hi[0] - lo[0], hi[1] - lo[1]), 100.0f);
                v->zoom = fminf(s_w, s_h) / (ext * 1.4f);
            }
        }
        if (input_action(app, KM_CLIP_BOX_SELECT)) {
            s_drag = 2, s_press = io->MousePos, s_drag_moved = true, s_drag_area = area;
        }
    }
    if (c && hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && s_drag == 0) {
        s_press = io->MousePos;
        s_drag_moved = false;
        s_drag_area = area;
        int hit = pick_track(v, c, f, mx, my);
        if (io->KeyCtrl) { // add a tracker here
            float n[2];
            clip_px_to_norm(c, to_px(v, mx), to_py(v, my), n);
            if (n[0] >= 0 && n[0] <= 1 && n[1] >= 0 && n[1] <= 1) {
                select_all(c, 0);
                int t = clip_track_add(c, c->active_object, n, f);
                if (t >= 0) {
                    c->tracks[t].flags |= TRACK_SELECTED;
                    c->active_track = t;
                    undo_push(app, N_("Adicionar tracker"));
                }
            }
        } else if (hit >= 0) {
            MovieTrack* t = &c->tracks[hit];
            if (io->KeyShift) {
                t->flags ^= TRACK_SELECTED;
            } else if (!(t->flags & TRACK_SELECTED)) {
                select_all(c, 0);
                t->flags |= TRACK_SELECTED;
            }
            if (t->flags & TRACK_SELECTED) c->active_track = hit;
            s_drag = (t->flags & TRACK_SELECTED) && !(t->flags & TRACK_LOCKED) ? 1 : 0;
        } else {
            if (!io->KeyShift) select_all(c, 0);
            s_drag = 2;
        }
    }
    if (c && s_drag && s_drag_area == area) {
        ImVec2_c d = io->MouseDelta;
        if (fabsf(io->MousePos.x - s_press.x) + fabsf(io->MousePos.y - s_press.y) > 3) s_drag_moved = true;
        if (s_drag == 1 && s_drag_moved && (d.x != 0 || d.y != 0)) {
            float dn[2] = { d.x / v->zoom / (float)c->width, -d.y / v->zoom / (float)c->height };
            for (int i = 0; i < c->track_count; i++) {
                MovieTrack* t = &c->tracks[i];
                if (!(t->flags & TRACK_SELECTED) || (t->flags & TRACK_LOCKED) || !visible_track(c, t)) continue;
                const TrackMarker* m = clip_track_marker_at(t, f);
                if (!m) continue;
                TrackMarker nm = *m;
                nm.frame = f;
                nm.flags &= ~(MARKER_TRACKED | MARKER_DISABLED);
                nm.correlation = 1;
                nm.pos[0] += dn[0], nm.pos[1] += dn[1];
                clip_track_set_marker(t, &nm);
            }
            clip_touch(c);
        }
        if (s_drag == 2 && s_drag_moved) ui_select_box(dl, s_press, io->MousePos);
        bool released = !igIsMouseDown_Nil(ImGuiMouseButton_Left) && !(s_drag == 2 && !s_drag_moved);
        if (s_drag == 2 && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && s_drag_moved && s_press.x != io->MousePos.x)
            released = true;
        if (released) {
            if (s_drag == 1 && s_drag_moved) undo_push(app, N_("Mover marcadores"));
            if (s_drag == 2 && s_drag_moved) {
                float ax = fminf(s_press.x, io->MousePos.x), bx = fmaxf(s_press.x, io->MousePos.x);
                float ay = fminf(s_press.y, io->MousePos.y), by = fmaxf(s_press.y, io->MousePos.y);
                for (int i = 0; i < c->track_count; i++) {
                    MovieTrack* t = &c->tracks[i];
                    const TrackMarker* m = visible_track(c, t) ? clip_track_marker_at(t, f) : NULL;
                    if (!m) continue;
                    float px, py;
                    clip_norm_to_px(c, m->pos, &px, &py);
                    float sx = to_x(v, px), sy = to_y(v, py);
                    if (sx >= ax && sx <= bx && sy >= ay && sy <= by) t->flags |= TRACK_SELECTED;
                }
            }
            s_drag = 0;
        }
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) s_drag = 0;
    }
    igEndChild();
    {
        const UiSidebarTab tabs[4] = { { TAB_TRACK, TR("Rastrear") }, { TAB_CAMERA, TR("Câmera") },
                                       { TAB_SOLVE, TR("Resolver") }, { TAB_SCENE, TR("Cena") } };
        if (ui_sidebar_begin("clip_side", &v->side, c0.x, c0.y, c0.x + canvas.x, c0.y + canvas.y, tabs, 4, KM_CLIP_SIDEBAR)) {
            if (!c) {
                igTextWrapped("%s", TR("Abra um clipe para rastrear."));
                if (ui_button(TR("Abrir clipe..."), ICON_FILE_OPEN, -1)) app_clip_open(app);
            } else {
                switch (v->side.tab) {
                case TAB_CAMERA: tab_camera(app, c); break;
                case TAB_SOLVE:
                    tab_solve(app, c);
                    panel_quality(app, v, c);
                    break;
                case TAB_SCENE: tab_scene(app, c); break;
                default: tab_track(app, c); break;
                }
            }
        }
        ui_sidebar_end();
    }

    if (graph_h > 0) error_graph(app, v, c, f, c0.x, c0.y + canvas.y, canvas.x, graph_h);
    // Footer: the clip, the frame, the trackers on it, the solve's error
    igSetCursorScreenPos(V2(c0.x, c0.y + canvas.y + graph_h));
    igAlignTextToFramePadding();
    if (c) {
        const TrackObject* o = &c->objects[c->active_object];
        int on = clip_tracks_on_frame(c, c->active_object, f);
        char info[256];
        int n = snprintf(info, sizeof info, TR("%s   %d x %d   quadro %d de %d   %d trackers neste quadro   %.0f%%"), c->name,
                         c->width, c->height, f, c->frames, on, v->zoom * 100.0f);
        if (o->cam_count && n > 0 && n < (int)sizeof info)
            snprintf(info + n, sizeof info - (size_t)n, TR("   erro da solução %.3f px"), o->error);
        igTextUnformatted(info, NULL);
        if (on > 0 && on < 8) {
            igSameLine(0, 10 * sc);
            igTextColored((ImVec4_c){ 1.0f, 0.55f, 0.3f, 1.0f }, "%s", TR("(poucos trackers: o solver precisa de 8)"));
        }
    }
    ui_area_end();
    igPopStyleVar(1);
}
