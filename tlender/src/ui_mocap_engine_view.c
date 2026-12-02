// The Mocap tab's "Ajustar à imagem" and camera preview (ui_mocap_engine_view.h, plan RG4, PC).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "action.h"
#include "anim.h"
#include "app.h"
#include "armature.h"
#include "i18n.h"
#include "imagelib.h"
#include "mocap_engine_fit.h"
#include "mocap_engine_view.h"
#include "mocap_session.h"
#include "platform.h"
#include "refimage.h"
#include "scene.h"
#include "ui.h"
#include "ui_mocap_engine_view.h"

static struct {
    bool ready;
    MocapEngineView v;
    bool bones, boxes, cam_in_scene;
    int camera;            // the camera "Câmera na cena" made (-1: none)
    char camera_name[64];
    float* seg;
    int seg_cap;
} g_mv;

static void ensure(void) {
    if (g_mv.ready) return;
    g_mv.ready = true;
    g_mv.bones = g_mv.boxes = true; // the preview shows them (RGB MoCap's Camera Preview shows the bones)
    g_mv.camera = -1;
}

static void help(const char* text) {
    if (igIsItemHovered(0)) igSetTooltip("%s", text);
}

// The scene's frame as a result frame (the scene's first frame is the result's first)
static int result_frame(const App* app) {
    const Scene* s = &app->scene;
    return s->frame_current - (s->frame_start > 0 ? s->frame_start : 1);
}

// --- "Câmera na cena" ---------------------------------------------------------------------------------------------------
static int camera_index(App* app) {
    const Scene* s = &app->scene;
    if (g_mv.camera >= 0 && g_mv.camera < s->object_count && s->objects[g_mv.camera].type == OBJ_CAMERA &&
        !strcmp(s->objects[g_mv.camera].name, g_mv.camera_name))
        return g_mv.camera;
    if (g_mv.camera < 0 || !g_mv.camera_name[0]) return -1;
    for (int i = 0; i < s->object_count; i++) // its index moved (an object before it was deleted: the last result)
        if (s->objects[i].type == OBJ_CAMERA && !strcmp(s->objects[i].name, g_mv.camera_name)) return g_mv.camera = i;
    return -1;
}

static void camera_remove(App* app) {
    int c = camera_index(app);
    g_mv.camera = -1;
    if (c < 0) return;
    Scene* s = &app->scene;
    int keep = s->active != c ? s->active : -1;
    scene_select_only(s, c);
    app_delete_selected_objects(app);
    if (keep > c) keep--;
    if (keep >= 0 && keep < s->object_count) scene_select_only(s, keep);
}

static void camera_sync(App* app) {
    MocapEngineView* v = &g_mv.v;
    Scene* s = &app->scene;
    if (!v->have_cam || !v->have_rig) {
        app_set_status(app, "%s", TR("Câmera na cena: o resultado ainda não tem câmera."));
        return;
    }
    int c = camera_index(app);
    int keep = s->active;
    if (c < 0) {
        c = scene_add_camera(s, v3(0, 0, 0), v3(0, 0, 0));
        if (c < 0) return;
        scene_rename_object(s, c, TR("Câmera do vídeo"));
        snprintf(g_mv.camera_name, sizeof g_mv.camera_name, "%s", s->objects[c].name);
        g_mv.camera = c;
    }
    Object* o = &s->objects[c];
    float lens, sx, sy;
    mev_camera_lens_tl(&v->cam, &lens, &sx, &sy);
    o->cam_lens_mm = lens;
    o->cam.sensor_fit = CAM_FIT_AUTO;
    o->cam.sensor_w = 36.0f;
    o->cam.shift_x = sx, o->cam.shift_y = sy;
    s->render.res_x = v->cam.width, s->render.res_y = v->cam.height;
    int start = s->frame_start > 0 ? s->frame_start : 1;
    float w2c[16], world[16];
    mat4 M;
    if (v->cam.count == 1 || v->cam.still) {
        if (mev_camera_at(v, 0, w2c)) {
            mev_camera_world_tl(w2c, world);
            memcpy(M.m, world, sizeof world);
            object_set_world_matrix(o, M);
        }
    } else // a moving camera (ExMR's rotation path, FlowHMR's VGGT): a key per frame
        for (int f = 0; f < v->rig.frames; f++) {
            if (!mev_camera_at(v, f, w2c)) continue;
            mev_camera_world_tl(w2c, world);
            memcpy(M.m, world, sizeof world);
            object_set_world_matrix(&s->objects[c], M);
            anim_key_object(s, c, (float)(start + f), KEY_LOC | KEY_ROT, 0, 0);
        }
    // the video behind: the project's input.mp4 (the result's frames, from the trim's start)
    o = &s->objects[c];
    if (camera_ref_count(o) == 0) camera_ref_add(o);
    char video[1200];
    snprintf(video, sizeof video, "%s/input.mp4", v->project);
    scene_ref_set_image(s, o, 0, video);
    o->ref[0].user.start = start;
    o->ref[0].user.offset = 0;
    o->ref[0].user.frames = v->rig.frames;
    o->ref[0].alpha = 1.0f;
    o->show_ref_images = true;
    imagelib_sync(s);
    if (keep >= 0 && keep < s->object_count) scene_select_only(s, keep);
    app_evaluate(app);
}

void ui_mev_scene(App* app) {
    ensure();
    if (g_mv.cam_in_scene) camera_sync(app);
}

// --- The result ------------------------------------------------------------------------------------------------------------
void ui_mev_prepare(App* app, MocapSession* ms, MocapRigMotion* m) {
    ensure();
    MefFit f;
    char err[256];
    bool fitted = ms->set.fit_image && mef_load(ms->project, ms->kind, &f, err, sizeof err);
    if (fitted) mef_apply(m, &f);
    mev_set(&g_mv.v, ms->project, ms->kind, m, fitted ? &f : NULL);
    if (fitted) mef_fit_free(&f);
    else if (ms->set.fit_image && err[0]) snprintf(ms->fit_note, sizeof ms->fit_note, "%s", err);
    (void)app;
}

// --- The left column --------------------------------------------------------------------------------------------------
void ui_mev_sidebar(App* app, MocapSession* ms, bool busy) {
    ensure();
    igSeparatorText(TR("Ajustar à imagem"));
    igBeginDisabled(busy);
    bool can = ms->project[0] && ms->kind[0] && ms->engine_ok;
    if (igCheckbox(TR("Ajustar à imagem"), &ms->set.fit_image) && can && ms->state == MS_DONE) {
        MefFit f;
        char err[256];
        if (!ms->set.fit_image || mef_load(ms->project, ms->kind, &f, err, sizeof err)) {
            if (ms->set.fit_image) mef_fit_free(&f);
            ms->result_serial++; // the result goes into the scene again (with or without the moves)
        } else ms_fit_only(ms);
    }
    help(TR("Recoloca o corpo por quadro pelos pontos 2D do vídeo (a pose fica a do modelo; mudam o lugar e o giro do corpo "
            "no mundo). Medido na webcam contra duas câmeras: bem menos erro que o RGB MoCap puro."));
    igBeginDisabled(!ms->set.fit_image);
    const char* srcs[] = { TR("Pontos 2D: automático"), TR("Pontos 2D: RGB MoCap (Sapiens2)"), TR("Pontos 2D: RTMW-x (Tlender)") };
    int src = ms->set.fit_2d >= 0 && ms->set.fit_2d <= 2 ? ms->set.fit_2d : 0;
    igSetNextItemWidth(-1);
    if (igCombo_Str_arr("##fit2d", &src, srcs, 3, 3)) ms->set.fit_2d = src;
    help(TR("Automático usa os pontos que o próprio RGB MoCap já calculou (ExMR, Sapiens2: na hora); sem eles roda o RTMW-x do "
            "Tlender no vídeo (~1 s para cada 1,4 s de vídeo). Os dois mediram o mesmo erro."));
    igSetNextItemWidth(-1);
    igDragFloat("##fithfov", &ms->set.fit_hfov, 0.5f, 0.0f, 150.0f, ms->set.fit_hfov > 1 ? TR("Campo de visão %.1f°") : TR("Campo de visão: automático"), 0);
    help(TR("A abertura horizontal da câmera do vídeo. Automático: 60° (a lente do RGB MoCap é só um palpite pela diagonal da imagem). "
            "Webcams e celulares costumam ter 60-80°."));
    igBeginDisabled(!can || ms->state != MS_DONE);
    if (igButton(TR("Ajustar de novo"), V2(-1, 0))) ms_fit_only(ms);
    igEndDisabled();
    igEndDisabled();
    igEndDisabled();
    if (ms->fit_note[0]) igTextDisabled("%s", ms->fit_note);
    igSeparatorText(TR("Prévia da câmera"));
    igCheckbox(TR("Ossos sobre o vídeo"), &g_mv.bones);
    help(TR("Os ossos do resultado projetados pela câmera do vídeo (a do ajuste à imagem, ou a do RGB MoCap)."));
    igCheckbox(TR("Caixa do rastreio"), &g_mv.boxes);
    help(TR("A caixa da pessoa que o rastreio seguiu: cheia onde ela foi vista, tracejada onde não."));
    bool was = g_mv.cam_in_scene;
    if (igCheckbox(TR("Câmera na cena"), &g_mv.cam_in_scene)) {
        if (g_mv.cam_in_scene && !was) camera_sync(app);
        else if (!g_mv.cam_in_scene) camera_remove(app), undo_push(app, N_("Câmera do vídeo"));
        if (g_mv.cam_in_scene) undo_push(app, N_("Câmera do vídeo"));
    }
    help(TR("Uma câmera do Tlender com a lente e o lugar da câmera do vídeo e o vídeo de fundo: olhe por ela (Numpad 0) "
            "para ver a armature sobre o vídeo."));
    if (g_mv.v.have_cam && g_mv.v.cam.note[0] && igIsItemHovered(0)) igSetTooltip("%s", g_mv.v.cam.note);
    if (!g_mv.v.have_cam && g_mv.v.note[0]) igTextDisabled("%s", g_mv.v.note);
}

// --- Over the video -----------------------------------------------------------------------------------------------------
static void dashed_rect(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 col, float th) {
    const float dash = 8, gap = 6;
    for (int side = 0; side < 4; side++) {
        float ax = side == 1 ? x1 : x0, ay = side == 2 ? y1 : y0, bx = side == 3 ? x0 : x1, by = side == 0 ? y0 : y1;
        if (side == 1) ax = bx = x1;
        if (side == 3) ax = bx = x0;
        if (side == 0) ay = by = y0;
        if (side == 2) ay = by = y1;
        float len = hypotf(bx - ax, by - ay);
        for (float d = 0; d < len; d += dash + gap) {
            float e = fminf(len, d + dash);
            ImDrawList_AddLine(dl, V2(ax + (bx - ax) * d / len, ay + (by - ay) * d / len), V2(ax + (bx - ax) * e / len, ay + (by - ay) * e / len),
                               col, th);
        }
    }
}

void ui_mev_overlay(App* app, float x, float y, float w, float h) { ui_mev_overlay_at(app, x, y, w, h, result_frame(app)); }

void ui_mev_overlay_at(App* app, float x, float y, float w, float h, int f) {
    ensure();
    MocapEngineView* v = &g_mv.v;
    if (!v->have_rig) return;
    ImDrawList* dl = igGetWindowDrawList();
    int W = v->have_cam ? v->cam.width : 0, H = v->have_cam ? v->cam.height : 0;
    if (W <= 0 || H <= 0) return;
    float sx = w / (float)W, sy = h / (float)H;
    ImDrawList_PushClipRect(dl, V2(x, y), V2(x + w, y + h), true);
    if (g_mv.boxes) {
        float b[4];
        bool seen = true;
        if (mev_box_at(v, f, b, &seen)) {
            ImU32 col = seen ? 0xFFBFE740 : 0xFF62BDFF; // RGB MoCap's #40e7bf / #ffbd62 (ABGR)
            if (seen) ImDrawList_AddRect(dl, V2(x + b[0] * sx, y + b[1] * sy), V2(x + b[2] * sx, y + b[3] * sy), col, 0, 2.0f, 0);
            else dashed_rect(dl, x + b[0] * sx, y + b[1] * sy, x + b[2] * sx, y + b[3] * sy, col, 2);
        }
    }
    if (g_mv.bones) {
        int need = v->rig.bones * 2;
        if (need > g_mv.seg_cap) {
            float* n = realloc(g_mv.seg, sizeof(float) * 4 * (size_t)need);
            if (n) g_mv.seg = n, g_mv.seg_cap = need;
        }
        int n = g_mv.seg ? mev_project_bones(v, f, g_mv.seg, g_mv.seg_cap) : 0;
        for (int i = 0; i < n; i++) {
            const float* s = g_mv.seg + (size_t)i * 4;
            ImDrawList_AddLine(dl, V2(x + s[0] * sx, y + s[1] * sy), V2(x + s[2] * sx, y + s[3] * sy), 0xFF4ACFFF, 2.0f); // #ffcf4a
        }
    }
    ImDrawList_PopClipRect(dl);
    const char* lab = v->fitted ? TR("câmera: ajuste à imagem") : TR("câmera: RGB MoCap");
    ImDrawList_AddText_Vec2(dl, V2(x + 6, y + h - 20), 0xFFDDDDDD, lab, NULL);
}

void ui_mev_describe(char* out, size_t cap) {
    ensure();
    const MocapEngineView* v = &g_mv.v;
    snprintf(out, cap, "prévia: resultado %s, câmera %s (%s, %d matriz(es)), caixas %d, ajustado %s, câmera na cena %s",
             v->have_rig ? "sim" : "não", v->have_cam ? "sim" : "não", v->have_cam ? (v->cam.still ? "parada" : "em movimento") : "-",
             v->cam.count, v->nboxes, v->fitted ? "sim" : "não", g_mv.camera >= 0 ? g_mv.camera_name : "não");
}

void ui_mev_set_options(App* app, bool bones, bool boxes, bool camera_in_scene) {
    ensure();
    bool was = g_mv.cam_in_scene;
    g_mv.bones = bones, g_mv.boxes = boxes, g_mv.cam_in_scene = camera_in_scene;
    if (camera_in_scene && !was) camera_sync(app);
    else if (!camera_in_scene && was) camera_remove(app);
}

int ui_mev_camera_object(void) { return g_mv.ready ? g_mv.camera : -1; }

float ui_mev_check_scene(App* app, int armature) {
    ensure();
    Scene* s = &app->scene;
    int c = camera_index(app);
    MocapEngineView* v = &g_mv.v;
    if (c < 0 || armature < 0 || armature >= s->object_count || !v->have_rig) return -1;
    const Armature* a = object_armature_c(s, &s->objects[armature]);
    if (!a) return -1;
    int f = result_frame(app);
    mat4 cw = object_matrix(&s->objects[c]), aw = object_matrix(&s->objects[armature]);
    CameraView cv; // Tlender's own camera: a pixel's tangents in its frame (x right, y up, z forward)
    camera_view_params(&s->objects[c].cam, s->objects[c].cam_lens_mm, v->cam.width, v->cam.height, &cv);
    float worst = 0;
    for (int j = 0; j < a->bone_count && j < v->rig.bones; j++) {
        const float* W = v->rig.world + ((size_t)f * v->rig.bones + j) * 16;
        float X[3] = { W[3], W[7], W[11] }, uv[2];
        if (!mev_project_point(v, f, X, uv)) continue;
        vec3 h = mat4_mul_point(aw, v3(a->bones[j].pose.m[12], a->bones[j].pose.m[13], a->bones[j].pose.m[14]));
        float d[3] = { h.x - cw.m[12], h.y - cw.m[13], h.z - cw.m[14] }, l[3];
        for (int k = 0; k < 3; k++) {
            float n2 = cw.m[k * 4] * cw.m[k * 4] + cw.m[k * 4 + 1] * cw.m[k * 4 + 1] + cw.m[k * 4 + 2] * cw.m[k * 4 + 2];
            l[k] = (d[0] * cw.m[k * 4] + d[1] * cw.m[k * 4 + 1] + d[2] * cw.m[k * 4 + 2]) / n2;
        }
        if (l[2] > -1e-4f) continue;
        float ndx = (l[0] / -l[2] - cv.off_x) / cv.half_w, ndy = (l[1] / -l[2] - cv.off_y) / cv.half_h;
        float u = (ndx + 1) * 0.5f * v->cam.width, vv = (1 - ndy) * 0.5f * v->cam.height;
        worst = fmaxf(worst, hypotf(u - uv[0], vv - uv[1]));
    }
    return worst;
}
