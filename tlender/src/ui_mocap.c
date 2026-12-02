// The Mocap tab's editor (ED_MOCAP, plan item MC11 of notas-dev/mocap-por-video-plano.md, section 3): the assistant of
// six steps in a bar at the top (Fontes, Sincronizar, Calibrar, Rastrear, Limpar, Aplicar), each with its own panel.
// The default does everything by itself (a step runs when it is opened the first time, "Fazer tudo" runs them all);
// the fine tuning is folded. Every step can be redone without losing the others (the later ones go stale, kept).
// The work is mocap_wizard.c's, on its thread; this file draws and edits. The same editor on the PC and on Tlender
// Mobile: the cards stack in one column on a narrow screen and the targets grow with the touch size.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "face_rig.h"
#include "i18n.h"
#include "icons.h"
#include "image.h"
#include "mocap_cam.h"
#include "mocap_claude.h"
#include "mocap_face_preview.h"
#include "mocap_presence.h"
#include "mocap_link.h"
#include "mocap_models.h"
#include "mocap_wizard.h"
#include "platform.h"
#include "platform_files.h"
#include "qrcode.h"
#include "ui.h"
#include "video_in.h"
#include "viewtex.h"

#ifdef __ANDROID__
#include <sys/system_properties.h>
#include "../android/tl_android.h"
#endif

#define COL(r, g, b, a) ((ImU32)(((unsigned)(a) << 24) | ((unsigned)(b) << 16) | ((unsigned)(g) << 8) | (unsigned)(r)))
#define MAX_DEVS 8

static const ImGuiWindowFlags AREA_WIN = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar |
                                         ImGuiWindowFlags_NoBringToFrontOnFocus;

typedef struct View3 {
    float yaw, pitch, dist;
    float target[3];
} View3;

static struct {
    bool ready;
    MocapWizard w;
    int step;
    bool playing;
    TlImage thumb[MW_MAX_SOURCES];
    int thumb_rev[MW_MAX_SOURCES];
    const char* thumb_path_of[MW_MAX_SOURCES];
    TlImage frame[MW_MAX_SOURCES];
    int frame_k[MW_MAX_SOURCES];
    View3 view;
    int drag_src;
    // capture
    bool show_webcam, show_phone;
    MocapCamDevice devs[MAX_DEVS];
    int dev_count, dev_sel;
    bool listed;
    MocapCam* cam;
    TlImage cam_img;
    uint8_t* cam_rgba;
    int cam_w, cam_h, cam_serial;
    bool recording;
    double rec_origin;
    MocapLinkServer* server;
    char addresses[256];
    QrCode qr;
    bool qr_ok;
    TlImage phone_img[MOCAP_LINK_MAX_PHONES];
    uint8_t* phone_rgba[MOCAP_LINK_MAX_PHONES];
    int phone_w[MOCAP_LINK_MAX_PHONES], phone_h[MOCAP_LINK_MAX_PHONES], phone_serial[MOCAP_LINK_MAX_PHONES];
    // this device as a camera of a PC (Tlender Mobile, or a PC for another one)
    MocapLinkClient* client;
    char host[64];
    int port;
    TlImage client_img;
    uint8_t* client_rgba;
    int client_w, client_h, client_serial;
    double link_poll;
    // the cleanup's span, the application
    double sel0, sel1;
    bool selecting, before_after;
    int body_target, face_target;
    bool fingers;
    char msg[256];
    int img_rev;
    bool models_wait;
    bool framed; // the 3D view was fitted to the calibrated cameras
    // the face preview (mocap_face_preview.h): built once on a thread, drawn when the face's frame changes
    MfPreview* pv;
    TlThread* pv_thread;
    volatile int32_t pv_state; // 0 not built, 1 building, 2 ready, 3 failed
    TlImage pv_img;
    uint8_t* pv_rgba;
    int pv_key, pv_size;
    bool pv_still;  // the head kept straight (else it turns as the camera saw it)
    bool no_polish, all_keys; // Aplicar: no layer for the polish above / the mocap keyed on every frame
    bool face_mesh; // the face's points drawn over its video
} g_mo;

static void ensure(void) {
    if (g_mo.ready) return;
    mw_init(&g_mo.w);
    g_mo.ready = true;
    g_mo.view.yaw = 0.6f, g_mo.view.pitch = 0.32f, g_mo.view.dist = 6.0f;
    g_mo.view.target[2] = 0.9f;
    g_mo.port = MOCAP_LINK_PORT;
    g_mo.drag_src = -1;
    g_mo.face_target = -1;
    g_mo.fingers = true;
    g_mo.face_mesh = true;
    g_mo.pv_key = -1;
    for (int i = 0; i < MW_MAX_SOURCES; i++) g_mo.frame_k[i] = -1;
}

MocapWizard* ui_mocap_wizard(void) {
    ensure();
    return &g_mo.w;
}
int ui_mocap_step(void) { return g_mo.step; }
void ui_mocap_set_step(int step) {
    if (step >= 0 && step < MW_STEP_COUNT) g_mo.step = step;
}

static bool touch_ui(App* app) { return platform_touch_screen() || app->prefs.touch_size > 1.15f; }

// --- Textures -------------------------------------------------------------------------------------------------------------
static void tex_from_rgba(TlImage* img, const uint8_t* rgba, int w, int h, const char* path) {
    size_t n = (size_t)w * h;
    if (img->width != w || img->height != h || !img->texels) {
        free(img->texels);
        img->texels = malloc(n * 4);
        img->width = w, img->height = h;
    }
    if (!img->texels) return;
    for (int y = 0; y < h; y++) memcpy(img->texels + (size_t)(h - 1 - y) * w, rgba + (size_t)y * w * 4, (size_t)w * 4);
    snprintf(img->path, sizeof img->path, "%s", path);
    img->revision = ++g_mo.img_rev;
}

static bool draw_tex(App* app, TlImage* img, float x, float y, float w, float h) {
    if (!img->texels || img->width <= 0) return false;
    int tw = 0, th = 0;
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, img, &tw, &th);
    if (!set) return false;
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    ImDrawList_AddImage(igGetWindowDrawList(), ref, V2(x, y), V2(x + w, y + h), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
    return true;
}

static TlImage* thumb_tex(int i) {
    MwSource* m = &g_mo.w.src[i];
    if (!m->thumb) return NULL;
    if (g_mo.thumb_rev[i] != m->thumb_rev || g_mo.thumb_path_of[i] != (const char*)m->thumb) {
        char p[64];
        snprintf(p, sizeof p, "mocap://thumb/%d/%d", i, m->thumb_rev);
        tex_from_rgba(&g_mo.thumb[i], m->thumb, m->thumb_w, m->thumb_h, p);
        g_mo.thumb_rev[i] = m->thumb_rev;
        g_mo.thumb_path_of[i] = (const char*)m->thumb;
    }
    return &g_mo.thumb[i];
}

// The source's frame at take time t (asked of the decoder, shown when ready); NULL outside the source
static TlImage* frame_tex(int i, double t) {
    int k = mw_source_frame(&g_mo.w, i, t);
    if (k < 0) return NULL;
    TlImage* img = &g_mo.frame[i];
    if (k != g_mo.frame_k[i]) {
        snprintf(img->path, sizeof img->path, "mocap://frame/%d", i);
        if (video_in_show_within(g_mo.w.take.sources[i].path, VIDEO_MOVIE, k + 1, 0.02, img)) g_mo.frame_k[i] = k;
    }
    return img->texels ? img : NULL;
}

static void forget_textures(void) {
    for (int i = 0; i < MW_MAX_SOURCES; i++) {
        image_data_free(&g_mo.thumb[i]);
        memset(&g_mo.thumb[i], 0, sizeof g_mo.thumb[i]);
        g_mo.thumb_rev[i] = 0, g_mo.thumb_path_of[i] = NULL;
        image_data_free(&g_mo.frame[i]);
        memset(&g_mo.frame[i], 0, sizeof g_mo.frame[i]);
        g_mo.frame_k[i] = -1;
    }
}

// --- The 3D view (an orbit camera drawn with the draw list) -----------------------------------------------------------
typedef struct Proj {
    float px, py, pw, ph;
    float pos[3], fwd[3], right[3], up[3], f;
} Proj;

static void proj_setup(Proj* p, const View3* v, float x, float y, float w, float h) {
    p->px = x, p->py = y, p->pw = w, p->ph = h;
    float cp = cosf(v->pitch), sp = sinf(v->pitch), cy = cosf(v->yaw), sy = sinf(v->yaw);
    p->pos[0] = v->target[0] + v->dist * cp * sy;
    p->pos[1] = v->target[1] - v->dist * cp * cy;
    p->pos[2] = v->target[2] + v->dist * sp;
    for (int k = 0; k < 3; k++) p->fwd[k] = v->target[k] - p->pos[k];
    float l = sqrtf(p->fwd[0] * p->fwd[0] + p->fwd[1] * p->fwd[1] + p->fwd[2] * p->fwd[2]);
    for (int k = 0; k < 3; k++) p->fwd[k] /= l;
    p->right[0] = p->fwd[1], p->right[1] = -p->fwd[0], p->right[2] = 0; // fwd x Z
    l = sqrtf(p->right[0] * p->right[0] + p->right[1] * p->right[1]);
    if (l < 1e-6f) p->right[0] = 1, l = 1;
    p->right[0] /= l, p->right[1] /= l;
    p->up[0] = p->right[1] * p->fwd[2] - p->right[2] * p->fwd[1];
    p->up[1] = p->right[2] * p->fwd[0] - p->right[0] * p->fwd[2];
    p->up[2] = p->right[0] * p->fwd[1] - p->right[1] * p->fwd[0];
    p->f = 1.0f / tanf(25.0f * 3.14159265f / 180.0f); // 50 degrees vertically
}

static bool proj(const Proj* p, const float X[3], ImVec2_c* out) {
    float d[3] = { X[0] - p->pos[0], X[1] - p->pos[1], X[2] - p->pos[2] };
    float z = d[0] * p->fwd[0] + d[1] * p->fwd[1] + d[2] * p->fwd[2];
    if (z < 0.05f) return false;
    float x = (d[0] * p->right[0] + d[1] * p->right[1] + d[2] * p->right[2]) / z;
    float y = (d[0] * p->up[0] + d[1] * p->up[1] + d[2] * p->up[2]) / z;
    float s = p->ph * 0.5f * p->f;
    *out = V2(p->px + p->pw * 0.5f + x * s, p->py + p->ph * 0.5f - y * s);
    return true;
}

static void line3(ImDrawList* dl, const Proj* p, const float a[3], const float b[3], ImU32 col, float th) {
    ImVec2_c pa, pb;
    if (proj(p, a, &pa) && proj(p, b, &pb)) ImDrawList_AddLine(dl, pa, pb, col, th);
}

static const uint8_t k_bones[][2] = {
    { MBJ_HIPS, MBJ_SPINE }, { MBJ_SPINE, MBJ_CHEST }, { MBJ_CHEST, MBJ_UPPER_CHEST }, { MBJ_UPPER_CHEST, MBJ_NECK },
    { MBJ_NECK, MBJ_HEAD }, { MBJ_HEAD, MBJ_HEAD_TOP }, { MBJ_UPPER_CHEST, MBJ_L_SHOULDER }, { MBJ_L_SHOULDER, MBJ_L_UPPER_ARM },
    { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM }, { MBJ_L_LOWER_ARM, MBJ_L_HAND }, { MBJ_L_HAND, MBJ_L_HAND_TIP },
    { MBJ_UPPER_CHEST, MBJ_R_SHOULDER }, { MBJ_R_SHOULDER, MBJ_R_UPPER_ARM }, { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM },
    { MBJ_R_LOWER_ARM, MBJ_R_HAND }, { MBJ_R_HAND, MBJ_R_HAND_TIP }, { MBJ_HIPS, MBJ_L_UPPER_LEG }, { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG },
    { MBJ_L_LOWER_LEG, MBJ_L_FOOT }, { MBJ_L_FOOT, MBJ_L_TOES }, { MBJ_L_TOES, MBJ_L_TOE_TIP }, { MBJ_HIPS, MBJ_R_UPPER_LEG },
    { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG }, { MBJ_R_LOWER_LEG, MBJ_R_FOOT }, { MBJ_R_FOOT, MBJ_R_TOES }, { MBJ_R_TOES, MBJ_R_TOE_TIP },
};
#define NBONES ((int)(sizeof k_bones / sizeof k_bones[0]))

static ImU32 side_col(int a, int b, int alpha) {
    bool left = (b >= MBJ_L_SHOULDER && b <= MBJ_L_HAND_TIP) || (b >= MBJ_L_UPPER_LEG && b <= MBJ_L_TOE_TIP);
    bool right = (b >= MBJ_R_SHOULDER && b <= MBJ_R_HAND_TIP) || (b >= MBJ_R_UPPER_LEG && b <= MBJ_R_TOE_TIP);
    (void)a;
    return left ? COL(255, 200, 80, alpha) : (right ? COL(64, 154, 255, alpha) : COL(224, 224, 224, alpha));
}

static void draw_skeleton3(ImDrawList* dl, const Proj* p, const float* j, int alpha, float th) {
    for (int i = 0; i < NBONES; i++) line3(dl, p, &j[k_bones[i][0] * 3], &j[k_bones[i][1] * 3], side_col(k_bones[i][0], k_bones[i][1], alpha), th);
}

// The T pose of a profile (the calibration's actor before any tracking)
static void rest_pose(const MocapActorProfile* pr, float* j) {
    float root[3] = { 0, 0, pr->offset[MBJ_HIPS][2] };
    float rot[MBJ_COUNT][4];
    for (int k = 0; k < MBJ_COUNT; k++) rot[k][0] = 1, rot[k][1] = rot[k][2] = rot[k][3] = 0;
    mocap_skel_fk(pr, root, (const float(*)[4])rot, j);
}

// A camera as a small pyramid: center C, axes right/down/forward (world), the frame's aspect
static void draw_cam3(ImDrawList* dl, const Proj* p, const float C[3], const float* r, const float* d, const float* f, float aspect,
                      ImU32 col, const char* label) {
    float s = 0.35f, hw = 0.5f * s, hh = hw / (aspect > 0 ? aspect : 1.6f);
    float c[4][3];
    for (int k = 0; k < 4; k++) {
        float sx = (k == 0 || k == 3) ? -hw : hw, sy = k < 2 ? -hh : hh;
        for (int a = 0; a < 3; a++) c[k][a] = C[a] + f[a] * s * 0.9f + r[a] * sx + d[a] * sy;
    }
    for (int k = 0; k < 4; k++) {
        line3(dl, p, C, c[k], col, 1.5f);
        line3(dl, p, c[k], c[(k + 1) % 4], col, 1.5f);
    }
    float upm[3]; // a tick on the top edge: which side is up
    for (int a = 0; a < 3; a++) upm[a] = 0.5f * (c[0][a] + c[1][a]) - d[a] * 0.08f;
    line3(dl, p, c[0], upm, col, 1.5f);
    line3(dl, p, upm, c[1], col, 1.5f);
    ImVec2_c lp;
    if (label && proj(p, C, &lp)) ImDrawList_AddText_Vec2(dl, V2(lp.x + 4, lp.y - 16), col, label, NULL);
}

// The view's frame: background, interaction (drag turns, wheel zooms), the floor
static bool view3_begin(App* app, const char* id, float w, float h, Proj* p) {
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c p0 = igGetCursorScreenPos();
    igInvisibleButton(id, V2(w, h), 0);
    ImGuiIO* io = igGetIO_Nil();
    if (igIsItemActive()) {
        g_mo.view.yaw += io->MouseDelta.x * 0.008f;
        g_mo.view.pitch = fminf(fmaxf(g_mo.view.pitch + io->MouseDelta.y * 0.006f, -0.2f), 1.4f);
    }
    if (igIsItemHovered(0) && io->MouseWheel != 0.0f) g_mo.view.dist = fminf(fmaxf(g_mo.view.dist * powf(0.88f, io->MouseWheel), 1.5f), 40.0f);
    ImDrawList_AddRectFilled(dl, p0, V2(p0.x + w, p0.y + h), COL(36, 37, 40, 255), 4.0f * app->ui_scale, 0);
    ImDrawList_PushClipRect(dl, p0, V2(p0.x + w, p0.y + h), true);
    proj_setup(p, &g_mo.view, p0.x, p0.y, w, h);
    float c0 = roundf(g_mo.view.target[0]), c1 = roundf(g_mo.view.target[1]);
    for (int i = -6; i <= 6; i++) {
        float a[3] = { c0 + i * 0.5f, c1 - 3.0f, 0 }, b[3] = { c0 + i * 0.5f, c1 + 3.0f, 0 };
        line3(dl, p, a, b, i == 0 ? COL(80, 80, 84, 255) : COL(56, 57, 60, 255), 1.0f);
        float e[3] = { c0 - 3.0f, c1 + i * 0.5f, 0 }, g[3] = { c0 + 3.0f, c1 + i * 0.5f, 0 };
        line3(dl, p, e, g, i == 0 ? COL(80, 80, 84, 255) : COL(56, 57, 60, 255), 1.0f);
    }
    return true;
}

static void view3_end(void) { ImDrawList_PopClipRect(igGetWindowDrawList()); }

// The fingers of one hand (MC8) from the motion at time t
static void draw_hands3(ImDrawList* dl, const Proj* p, const MwMotion* m, double t) {
    if (!m->hands) return;
    int i = (int)floor((t - m->t0) * m->rate + 0.5);
    if (i < 0 || i >= m->frames) return;
    MhHandModel hm;
    mh_model_default(&hm, 0.185f * (m->profile.height > 0 ? m->profile.height : 1.75f) / 1.75f);
    for (int h = 0; h < 2; h++) {
        if (!m->hand_ok[i * 2 + h]) continue;
        float pts[MH_POINTS][3];
        mh_pose_points(&hm, h, &m->hands[i * 2 + h], pts, NULL);
        for (int f = 0; f < 5; f++) {
            line3(dl, p, pts[0], pts[1 + 4 * f], COL(240, 240, 240, 200), 1.0f);
            for (int k = 0; k < 3; k++) line3(dl, p, pts[1 + 4 * f + k], pts[2 + 4 * f + k], COL(240, 240, 240, 200), 1.0f);
        }
    }
}

// The motion at the playhead (and, faint, a second one: before/after of the cleanup), the contacts, the cameras
static void draw_scene3(App* app, float w, float h, bool cameras) {
    MocapWizard* W = &g_mo.w;
    Proj p;
    view3_begin(app, "##view3", w, h, &p);
    ImDrawList* dl = igGetWindowDrawList();
    float j[MBJ_COUNT * 3];
    const MwMotion* m = mw_result(W);
    bool have = mw_motion_at(m, W->time, j, NULL);
    if (have) {
        g_mo.view.target[0] += (j[MBJ_HIPS * 3] - g_mo.view.target[0]) * 0.15f; // the view follows the actor softly
        g_mo.view.target[1] += (j[MBJ_HIPS * 3 + 1] - g_mo.view.target[1]) * 0.15f;
        if (g_mo.before_after && m == &W->clean) {
            float j0[MBJ_COUNT * 3];
            if (mw_motion_at(&W->motion, W->time, j0, NULL)) draw_skeleton3(dl, &p, j0, 90, 1.5f);
        }
        draw_skeleton3(dl, &p, j, 255, 2.5f);
        draw_hands3(dl, &p, m, W->time);
        int i = (int)floor((W->time - m->t0) * m->rate + 0.5);
        if (i >= 0 && i < m->frames)
            for (int s = 0; s < 2; s++)
                if (m->contact[i * 2 + s]) {
                    int f = s == 0 ? MBJ_L_FOOT : MBJ_R_FOOT;
                    float q[3] = { j[f * 3], j[f * 3 + 1], 0 };
                    ImVec2_c c;
                    if (proj(&p, q, &c)) ImDrawList_AddCircleFilled(dl, c, 5.0f * app->ui_scale, COL(70, 220, 90, 255), 12);
                }
    } else {
        MocapActorProfile pr;
        mocap_skel_profile_default(&pr, W->found_height > 0 ? W->found_height : (W->set.actor_height > 0 ? W->set.actor_height : 1.75f));
        rest_pose(&pr, j);
        draw_skeleton3(dl, &p, j, 110, 1.5f);
    }
    if (cameras && !g_mo.framed) { // once per calibration: the view backs off until every camera is in it
        float rmax = 0;
        for (int i = 0; i < W->take.source_count; i++) {
            double C[3];
            if (W->cam_ok[i] && mocap_cam_center(&W->cam[i], 0, C)) {
                float dx = (float)C[0] - g_mo.view.target[0], dy = (float)C[1] - g_mo.view.target[1], dz = (float)C[2] - g_mo.view.target[2];
                rmax = fmaxf(rmax, sqrtf(dx * dx + dy * dy + dz * dz));
            }
        }
        if (rmax > 0) {
            g_mo.view.dist = fmaxf(6.0f, rmax * 2.3f);
            g_mo.framed = true;
        }
    }
    if (cameras) {
        for (int i = 0; i < W->take.source_count; i++) {
            if (!W->cam_ok[i]) continue;
            const MocapCamCalib* c = &W->cam[i];
            int k = mw_source_frame(W, i, W->time);
            double R[9], t[3];
            if (!mocap_cam_pose_at(c, k < 0 ? 0 : k, R, t)) continue;
            float C[3], r[3], d[3], f[3];
            for (int a = 0; a < 3; a++) {
                C[a] = -(float)(R[a] * t[0] + R[3 + a] * t[1] + R[6 + a] * t[2]);
                r[a] = (float)R[a], d[a] = (float)R[3 + a], f[a] = (float)R[6 + a];
            }
            const MocapSource* s = &W->take.sources[i];
            draw_cam3(dl, &p, C, r, d, f, s->height > 0 ? (float)s->width / s->height : 1.7f, COL(250, 180, 60, 255), s->name);
        }
        if (W->mode == MW_MODE_MONO && W->mono_cam && W->motion.frames > 0) {
            int i = (int)floor((W->time - W->motion.t0) * W->motion.rate + 0.5);
            if (i < 0) i = 0;
            if (i >= W->motion.frames) i = W->motion.frames - 1;
            const float* c = &W->mono_cam[(size_t)i * 12];
            float r[3] = { c[0], c[3], c[6] }, d[3] = { c[1], c[4], c[7] }, f[3] = { c[2], c[5], c[8] };
            const MocapSource* s = W->mono_source >= 0 ? &W->take.sources[W->mono_source] : NULL;
            draw_cam3(dl, &p, &c[9], r, d, f, s && s->height ? (float)s->width / s->height : 1.7f, COL(250, 180, 60, 255),
                      s ? s->name : "");
        }
    }
    view3_end();
}

// --- The face's points over its video ------------------------------------------------------------------------------------
// MediaPipe's face mesh contours (the 478 points' indices): the oval, the brows, the eyes, the lips, the nose's ridge
static const int16_t k_face_lines[][2] = {
    // oval
    { 10, 338 }, { 338, 297 }, { 297, 332 }, { 332, 284 }, { 284, 251 }, { 251, 389 }, { 389, 356 }, { 356, 454 }, { 454, 323 },
    { 323, 361 }, { 361, 288 }, { 288, 397 }, { 397, 365 }, { 365, 379 }, { 379, 378 }, { 378, 400 }, { 400, 377 }, { 377, 152 },
    { 152, 148 }, { 148, 176 }, { 176, 149 }, { 149, 150 }, { 150, 136 }, { 136, 172 }, { 172, 58 }, { 58, 132 }, { 132, 93 },
    { 93, 234 }, { 234, 127 }, { 127, 162 }, { 162, 21 }, { 21, 54 }, { 54, 103 }, { 103, 67 }, { 67, 109 }, { 109, 10 },
    // brows
    { 46, 53 }, { 53, 52 }, { 52, 65 }, { 65, 55 }, { 70, 63 }, { 63, 105 }, { 105, 66 }, { 66, 107 },
    { 276, 283 }, { 283, 282 }, { 282, 295 }, { 295, 285 }, { 300, 293 }, { 293, 334 }, { 334, 296 }, { 296, 336 },
    // eyes
    { 33, 7 }, { 7, 163 }, { 163, 144 }, { 144, 145 }, { 145, 153 }, { 153, 154 }, { 154, 155 }, { 155, 133 },
    { 33, 246 }, { 246, 161 }, { 161, 160 }, { 160, 159 }, { 159, 158 }, { 158, 157 }, { 157, 173 }, { 173, 133 },
    { 263, 249 }, { 249, 390 }, { 390, 373 }, { 373, 374 }, { 374, 380 }, { 380, 381 }, { 381, 382 }, { 382, 362 },
    { 263, 466 }, { 466, 388 }, { 388, 387 }, { 387, 386 }, { 386, 385 }, { 385, 384 }, { 384, 398 }, { 398, 362 },
    // lips (outer, inner)
    { 61, 146 }, { 146, 91 }, { 91, 181 }, { 181, 84 }, { 84, 17 }, { 17, 314 }, { 314, 405 }, { 405, 321 }, { 321, 375 }, { 375, 291 },
    { 61, 185 }, { 185, 40 }, { 40, 39 }, { 39, 37 }, { 37, 0 }, { 0, 267 }, { 267, 269 }, { 269, 270 }, { 270, 409 }, { 409, 291 },
    { 78, 95 }, { 95, 88 }, { 88, 178 }, { 178, 87 }, { 87, 14 }, { 14, 317 }, { 317, 402 }, { 402, 318 }, { 318, 324 }, { 324, 308 },
    { 78, 191 }, { 191, 80 }, { 80, 81 }, { 81, 82 }, { 82, 13 }, { 13, 312 }, { 312, 311 }, { 311, 310 }, { 310, 415 }, { 415, 308 },
    // the nose
    { 168, 6 }, { 6, 197 }, { 197, 195 }, { 195, 5 }, { 5, 4 }, { 4, 1 },
};

// The face frame of the take time (-1 none)
static int face_frame(const MocapWizard* W, double t) {
    const MwFace* f = &W->face;
    if (f->frames < 1) return -1;
    int k = (int)floor((t - f->t0) * f->rate + 0.5);
    return k >= 0 && k < f->frames && f->ok[k] ? k : -1;
}

static void draw_face_mesh(int i, float x, float y, float w, float h) {
    MocapWizard* W = &g_mo.w;
    const MwFace* f = &W->face;
    const MocapSource* s = &W->take.sources[i];
    if (!g_mo.face_mesh || f->source != i || !f->fr || s->width <= 0) return;
    int k = face_frame(W, W->time);
    if (k < 0) return;
    const MfFrame* fr = &f->fr[k];
    float hf = W->set.hfov_deg > 1.0f ? W->set.hfov_deg : 60.0f;
    float foc = 0.5f * (float)s->width / tanf(0.5f * hf * 3.14159265f / 180.0f), cx = 0.5f * s->width, cy = 0.5f * s->height;
    float sx = w / s->width, sy = h / s->height;
    static ImVec2_c pt[MF_LM];
    static bool okp[MF_LM];
    for (int p = 0; p < MF_LM; p++) {
        const float* l = fr->lm[p];
        float X = fr->R[0] * l[0] + fr->R[1] * l[1] + fr->R[2] * l[2] + fr->T[0];
        float Y = fr->R[3] * l[0] + fr->R[4] * l[1] + fr->R[5] * l[2] + fr->T[1];
        float Z = fr->R[6] * l[0] + fr->R[7] * l[1] + fr->R[8] * l[2] + fr->T[2];
        okp[p] = Z > 0.02f;
        if (okp[p]) pt[p] = V2(x + (foc * X / Z + cx) * sx, y + (foc * Y / Z + cy) * sy);
    }
    ImDrawList* dl = igGetWindowDrawList();
    for (int p = 0; p < MF_LM; p++)
        if (okp[p]) ImDrawList_AddRectFilled(dl, V2(pt[p].x - 0.6f, pt[p].y - 0.6f), V2(pt[p].x + 0.6f, pt[p].y + 0.6f), COL(120, 230, 255, 110), 0, 0);
    for (size_t e = 0; e < sizeof k_face_lines / sizeof k_face_lines[0]; e++) {
        int a = k_face_lines[e][0], b = k_face_lines[e][1];
        if (okp[a] && okp[b]) ImDrawList_AddLine(dl, pt[a], pt[b], COL(120, 230, 255, 220), 1.2f);
    }
    for (int e = 0; e < 2; e++) { // the irises
        int c = e ? MF_P_IRIS_B : MF_P_IRIS_A;
        if (!okp[c] || !okp[c + 1]) continue;
        float r = hypotf(pt[c + 1].x - pt[c].x, pt[c + 1].y - pt[c].y);
        ImDrawList_AddCircle(dl, pt[c], fmaxf(r, 1.5f), COL(255, 210, 90, 230), 16, 1.2f);
    }
}

// --- The 2D points over a source's frame -------------------------------------------------------------------------------
static const uint8_t k_coco[][2] = { { 15, 13 }, { 13, 11 }, { 16, 14 }, { 14, 12 }, { 11, 12 }, { 5, 11 }, { 6, 12 }, { 5, 6 },
                                     { 5, 7 }, { 6, 8 }, { 7, 9 }, { 8, 10 }, { 0, 1 }, { 0, 2 }, { 1, 3 }, { 2, 4 },
                                     { 15, 17 }, { 15, 19 }, { 16, 20 }, { 16, 22 } };

static void draw_overlay(int i, int k, float x, float y, float w, float h) {
    MocapWizard* W = &g_mo.w;
    const MwSource* m = &W->src[i];
    const MocapSource* s = &W->take.sources[i];
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_PushClipRect(dl, V2(x, y), V2(x + w, y + h), true); // what is drawn stays on the video
    draw_face_mesh(i, x, y, w, h);
    // only a face: the body's points there are the network's guesses (no body is solved from them)
    if (!m->kp || k < 0 || k >= m->frames || s->width <= 0 || W->mode == MW_MODE_FACE_ONLY || s->role == MOCAP_ROLE_FACE) {
        ImDrawList_PopClipRect(dl);
        return;
    }
    float sx = w / s->width, sy = h / s->height;
    const float* kp = &m->kp[(size_t)k * MBD_POINTS * 3];
    // the points that count as seen (mocap_presence.h); the others, the network's guesses (out of the frame), faint
    uint8_t sj[MBJ_COUNT] = { 0 };
    mocap_presence_from_2d(kp, s->width, s->height, NULL, sj);
    static const int8_t k_coco_mbj[23] = { MBJ_HEAD, MBJ_HEAD, MBJ_HEAD, MBJ_HEAD, MBJ_HEAD, MBJ_L_UPPER_ARM, MBJ_R_UPPER_ARM, MBJ_L_LOWER_ARM,
                                           MBJ_R_LOWER_ARM, MBJ_L_HAND, MBJ_R_HAND, MBJ_L_UPPER_LEG, MBJ_R_UPPER_LEG, MBJ_L_LOWER_LEG,
                                           MBJ_R_LOWER_LEG, MBJ_L_FOOT, MBJ_R_FOOT, MBJ_L_TOES, MBJ_L_TOES, MBJ_L_TOES, MBJ_R_TOES,
                                           MBJ_R_TOES, MBJ_R_TOES };
    for (size_t e = 0; e < sizeof k_coco / sizeof k_coco[0]; e++) {
        const float *a = &kp[k_coco[e][0] * 3], *b = &kp[k_coco[e][1] * 3];
        if (a[2] < 0.3f || b[2] < 0.3f) continue;
        bool left = k_coco[e][1] % 2 == 1 && k_coco[e][1] >= 5;
        bool seen = sj[k_coco_mbj[k_coco[e][0]]] && sj[k_coco_mbj[k_coco[e][1]]];
        int al = seen ? 230 : 55;
        ImU32 col = left ? COL(255, 200, 80, al) : COL(64, 154, 255, al);
        if (k_coco[e][1] < 5 || k_coco[e][0] == 11) col = COL(230, 230, 230, al);
        ImDrawList_AddLine(dl, V2(x + a[0] * sx, y + a[1] * sy), V2(x + b[0] * sx, y + b[1] * sy), col, seen ? 2.0f : 1.0f);
    }
    for (int hand = 0; hand < 2; hand++) // the fingers
        for (int f = 0; f < 5; f++)
            for (int q = 0; q < 4; q++) {
                int base = hand ? 112 : 91, a = q == 0 ? base : base + 1 + 4 * f + q - 1, b = base + 1 + 4 * f + q;
                if (kp[a * 3 + 2] < 0.3f || kp[b * 3 + 2] < 0.3f) continue;
                ImDrawList_AddLine(dl, V2(x + kp[a * 3] * sx, y + kp[a * 3 + 1] * sy), V2(x + kp[b * 3] * sx, y + kp[b * 3 + 1] * sy),
                                   COL(240, 240, 240, 170), 1.0f);
            }
    // the solved skeleton seen through this camera (white): how well the 3D fits the video
    if (W->cam_ok[i] && W->motion.frames > 0) {
        float j[MBJ_COUNT * 3];
        if (mw_motion_at(mw_result(W), W->time, j, NULL))
            for (int b = 0; b < NBONES; b++) {
                double A[3] = { j[k_bones[b][0] * 3], j[k_bones[b][0] * 3 + 1], j[k_bones[b][0] * 3 + 2] };
                double B[3] = { j[k_bones[b][1] * 3], j[k_bones[b][1] * 3 + 1], j[k_bones[b][1] * 3 + 2] };
                double ua, va, ub, vb;
                if (mocap_cam_project(&W->cam[i], k, A, &ua, &va) && mocap_cam_project(&W->cam[i], k, B, &ub, &vb))
                    ImDrawList_AddLine(dl, V2(x + (float)ua * sx, y + (float)va * sy), V2(x + (float)ub * sx, y + (float)vb * sy),
                                       COL(255, 255, 255, 120), 1.0f);
            }
    }
    ImDrawList_PopClipRect(dl);
}

// --- Time -----------------------------------------------------------------------------------------------------------------
static void span(double* t0, double* t1) {
    mw_span(&g_mo.w, t0, t1);
    if (*t1 <= *t0) *t1 = *t0 + 1.0;
}

// A transport row: play / pause and the time
static void transport(App* app, float sc) {
    MocapWizard* W = &g_mo.w;
    if (ui_icon_button("##mo_play", g_mo.playing ? ICON_PAUSE : ICON_PLAY, false, g_mo.playing ? TR("Pausar") : TR("Reproduzir")))
        g_mo.playing = !g_mo.playing;
    igSameLine(0, 6 * sc);
    double t0, t1;
    span(&t0, &t1);
    igText("%.2f s / %.2f s", W->time, t1);
    (void)app;
}

static ImU32 quality_col(int level, int alpha) {
    return level == MW_Q_GOOD ? COL(76, 175, 80, alpha) : (level == MW_Q_FAIR ? COL(240, 190, 50, alpha) : COL(225, 75, 60, alpha));
}

// The quality bar under the videos: one color per moment (green, yellow, red) and why; click/drag moves the playhead,
// with select a span is dragged (the cleanup's "corrigir um trecho")
static void quality_bar(App* app, float w, float h, bool select) {
    MocapWizard* W = &g_mo.w;
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c p0 = igGetCursorScreenPos();
    igInvisibleButton("##mo_qbar", V2(w, h), 0);
    double t0, t1;
    span(&t0, &t1);
    float sc = app->ui_scale;
    ImDrawList_AddRectFilled(dl, p0, V2(p0.x + w, p0.y + h), COL(50, 51, 55, 255), 3.0f * sc, 0);
    for (int i = 0; i < W->seg_count; i++) {
        const MwSegment* s = &W->seg[i];
        float a = p0.x + (float)((s->t0 - t0) / (t1 - t0)) * w, b = p0.x + (float)((s->t1 - t0) / (t1 - t0)) * w;
        ImDrawList_AddRectFilled(dl, V2(a, p0.y + 2), V2(fmaxf(b, a + 1), p0.y + h - 2), quality_col(s->level, 230), 0, 0);
    }
    if (select && g_mo.sel1 > g_mo.sel0) {
        float a = p0.x + (float)((g_mo.sel0 - t0) / (t1 - t0)) * w, b = p0.x + (float)((g_mo.sel1 - t0) / (t1 - t0)) * w;
        ImDrawList_AddRectFilled(dl, V2(a, p0.y), V2(b, p0.y + h), COL(120, 170, 255, 80), 0, 0);
        ImDrawList_AddRect(dl, V2(a, p0.y), V2(b, p0.y + h), COL(120, 170, 255, 255), 0, 1.5f, 0);
    }
    float px = p0.x + (float)((W->time - t0) / (t1 - t0)) * w;
    ImDrawList_AddLine(dl, V2(px, p0.y - 3), V2(px, p0.y + h + 3), COL(255, 255, 255, 255), 2.0f);
    ImGuiIO* io = igGetIO_Nil();
    double tm = t0 + (double)((io->MousePos.x - p0.x) / w) * (t1 - t0);
    if (tm < t0) tm = t0;
    if (tm > t1) tm = t1;
    if (igIsItemHovered(0)) {
        int why = 0, lv = mw_quality_at(W, tm, &why);
        if (lv >= 0) igSetTooltip("%.2f s: %s%s%s", tm, lv == MW_Q_GOOD ? TR("bom") : (lv == MW_Q_FAIR ? TR("razoável") : TR("ruim")),
                                  lv != MW_Q_GOOD ? " - " : "", lv != MW_Q_GOOD ? TR(mw_reason_label(why)) : "");
    }
    if (select && igIsItemActivated() && (io->KeyShift || touch_ui(app) || g_mo.selecting)) {
        g_mo.sel0 = g_mo.sel1 = tm;
        g_mo.selecting = true;
    }
    if (igIsItemActive()) {
        if (g_mo.selecting && select) {
            if (tm < g_mo.sel0) g_mo.sel0 = tm;
            else g_mo.sel1 = tm;
        }
        W->time = tm;
        g_mo.playing = false;
    } else if (g_mo.selecting) {
        g_mo.selecting = false;
    }
}

// --- The step bar ------------------------------------------------------------------------------------------------------
static ImU32 state_col(int st, int alpha) {
    switch (st) {
    case MW_RUNNING: return COL(70, 140, 230, alpha);
    case MW_DONE: return COL(80, 185, 95, alpha);
    case MW_STALE: return COL(230, 170, 60, alpha);
    case MW_FAILED: return COL(220, 80, 70, alpha);
    default: return COL(110, 110, 115, alpha);
    }
}

static const IconId k_step_icons[MW_STEP_COUNT] = { ICON_MOCAP_SOURCES, ICON_MOCAP_SYNC, ICON_MOCAP_CALIB,
                                                    ICON_MOCAP_TRACK, ICON_MOCAP_CLEAN, ICON_MOCAP_APPLY };

static void open_step(int s) {
    g_mo.step = s;
    MocapWizard* W = &g_mo.w;
    // the default does it by itself: a step never run starts when it is opened (and its inputs are there)
    if (!mw_busy(W) && W->state[s] == MW_TODO && mw_step_job(s) != MW_JOB_NONE && mw_can_run(W, s, NULL)) mw_start(W, mw_step_job(s));
}

static void step_bar(App* app, float sc, bool touch) {
    (void)app;
    MocapWizard* W = &g_mo.w;
    ImDrawList* dl = igGetWindowDrawList();
    float avail = igGetContentRegionAvail().x;
    float bh = (touch ? 46.0f : 34.0f) * sc, gap = 4.0f * sc;
    float right = (touch ? 150.0f : 120.0f) * sc;
    bool narrow = avail < 760.0f * sc;
    float bw = narrow ? (avail - gap * 5) / 6 : (avail - right - gap * 6) / 6;
    if (bw < 40 * sc) bw = 40 * sc;
    double now = tl_time_seconds();
    for (int s = 0; s < MW_STEP_COUNT; s++) {
        if (s) igSameLine(0, gap);
        ImVec2_c p = igGetCursorScreenPos();
        igPushID_Int(s);
        bool clicked = igInvisibleButton("##step", V2(bw, bh), 0);
        bool hov = igIsItemHovered(0);
        if (hov) igSetTooltip("%d. %s\n%s", s + 1, TR(mw_step_label(s)), TR(mw_step_hint(s)));
        igPopID();
        bool cur = g_mo.step == s;
        ImU32 bg = cur ? COL(70, 75, 88, 255) : (hov ? COL(58, 60, 66, 255) : COL(46, 47, 52, 255));
        ImDrawList_AddRectFilled(dl, p, V2(p.x + bw, p.y + bh), bg, 6.0f * sc, 0);
        if (cur) ImDrawList_AddRect(dl, p, V2(p.x + bw, p.y + bh), COL(120, 160, 230, 255), 6.0f * sc, 1.5f * sc, 0);
        int st = W->state[s];
        float r = bh * 0.28f;
        ImVec2_c c = V2(p.x + r + 8 * sc, p.y + bh * 0.5f);
        int alpha = st == MW_RUNNING ? (int)(170 + 85 * sinf((float)now * 6.0f)) : 255;
        ImDrawList_AddCircleFilled(dl, c, r, state_col(st, alpha), 20);
        char num[4];
        snprintf(num, sizeof num, "%d", s + 1);
        if (st == MW_DONE) icon_draw(dl, ICON_CHECK, c.x - r * 0.8f, c.y - r * 0.8f, r * 1.6f, 0xFFFFFFFF);
        else {
            ImVec2_c ts = igCalcTextSize(num, NULL, false, -1);
            ImDrawList_AddText_Vec2(dl, V2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), 0xFFFFFFFF, num, NULL);
        }
        float tx = c.x + r + 6 * sc;
        if (bw > 120 * sc) {
            float isz = icon_size();
            icon_draw(dl, k_step_icons[s], tx, p.y + (bh - isz) * 0.5f, isz, cur ? 0xFFFFFFFF : COL(200, 200, 205, 255));
            tx += isz + 4 * sc;
        }
        const char* label = TR(mw_step_label(s));
        ImVec2_c ts = igCalcTextSize(label, NULL, false, -1);
        if (tx + ts.x < p.x + bw - 4 * sc)
            ImDrawList_AddText_Vec2(dl, V2(tx, p.y + (bh - ts.y) * 0.5f), cur ? 0xFFFFFFFF : COL(210, 210, 215, 255), label, NULL);
        if (st == MW_RUNNING && W->progress > 0) { // the running step's progress under it
            float f = fminf(fmaxf(W->progress, 0.0f), 1.0f);
            ImDrawList_AddRectFilled(dl, V2(p.x + 4 * sc, p.y + bh - 3 * sc), V2(p.x + 4 * sc + (bw - 8 * sc) * f, p.y + bh - 1 * sc),
                                     COL(110, 170, 255, 255), 1.0f, 0);
        }
        if (clicked) open_step(s);
    }
    if (!narrow) igSameLine(0, gap * 2);
    igBeginDisabled(mw_busy(W) || !W->take.source_count);
    if (ui_button(TR("Fazer tudo"), ICON_PLAY, narrow ? avail : right - gap) && !mw_busy(W)) mw_start_all(W);
    igEndDisabled();
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        igSetTooltip("%s", TR("Sincroniza, calibra, rastreia e limpa sozinho; depois é só escolher onde aplicar."));
}

// The running job's line, or the step's last report
static void job_line(App* app, float sc) {
    MocapWizard* W = &g_mo.w;
    if (mw_busy(W)) {
        float avail = igGetContentRegionAvail().x;
        char ov[300];
        snprintf(ov, sizeof ov, "%s", W->status);
        igProgressBar(fminf(fmaxf(W->progress, 0.0f), 1.0f), V2(avail - 100 * sc, 0), ov);
        igSameLine(0, 6 * sc);
        if (igButton(TR("Cancelar"), V2(94 * sc, 0))) mw_cancel(W);
    } else if (W->report[g_mo.step][0]) {
        ImVec4_c c = W->state[g_mo.step] == MW_FAILED ? V4(0.95f, 0.5f, 0.45f, 1) : V4(0.7f, 0.72f, 0.76f, 1);
        igPushStyleColor_Vec4(ImGuiCol_Text, c);
        igTextWrapped("%s", W->report[g_mo.step]);
        igPopStyleColor(1);
    }
    if (g_mo.msg[0]) igTextColored(V4(1.0f, 0.8f, 0.4f, 1.0f), "%s", g_mo.msg);
    (void)app;
}

// A step whose inputs changed: a banner with "redo"
static void stale_banner(App* app, float sc) {
    MocapWizard* W = &g_mo.w;
    int s = g_mo.step;
    if (W->state[s] != MW_STALE || mw_busy(W) || mw_step_job(s) == MW_JOB_NONE) return;
    igTextColored(V4(0.95f, 0.72f, 0.3f, 1), "%s", TR("Um passo anterior mudou: este resultado está desatualizado."));
    igSameLine(0, 8 * sc);
    if (igSmallButton(TR("Refazer"))) mw_start(W, mw_step_job(s));
    (void)app;
}

// --- 1. Fontes -------------------------------------------------------------------------------------------------------------
static void media_dir(App* app, char* out, size_t cap) {
    char dir[1024] = "";
    if (app->filepath[0]) mocap_path_dir(app->filepath, dir, sizeof dir);
    else tl_config_dir(dir, sizeof dir);
    MocapTake* k = &g_mo.w.take;
    if (!k->path[0]) snprintf(k->path, sizeof k->path, "%s%smocap/Take_%lld%s", dir, dir[0] ? "/" : "", (long long)tl_unix_time(), MOCAP_TAKE_EXT);
    mocap_take_media_dir(k->path, out, cap);
}

static void add_videos(App* app) {
    char paths[16][1024];
    int n = platform_file_dialog_multi(app->window, TR("Vídeos"), "mp4;mov;avi;mkv;webm;m4v;mts;m2ts", paths, 16);
    for (int i = 0; i < n; i++) {
        char err[256] = "";
        if (mw_add_video(&g_mo.w, paths[i], err, sizeof err) < 0) snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
    }
}

static void record(App* app, bool on) {
    MocapWizard* W = &g_mo.w;
    char dir[1024], err[256] = "";
    media_dir(app, dir, sizeof dir);
    if (on) {
        tl_make_dirs(dir);
        g_mo.rec_origin = tl_time_seconds();
        W->take.clock_origin = g_mo.rec_origin;
        int started = 0;
        if (g_mo.cam) {
            char path[1100];
            snprintf(path, sizeof path, "%s/webcam_%lld", dir, (long long)tl_unix_time());
            if (mocap_cam_record_start(g_mo.cam, path, err, sizeof err)) started++;
            else snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
        }
        if (g_mo.server) started += mocap_link_record_start(g_mo.server, 0, 0, 0.0);
        g_mo.recording = started > 0;
        if (!started && !g_mo.msg[0]) snprintf(g_mo.msg, sizeof g_mo.msg, "%s", TR("Nenhuma câmera aberta."));
        return;
    }
    if (g_mo.cam && mocap_cam_recording(g_mo.cam)) {
        MocapSource s;
        mocap_source_init(&s);
        double first = 0.0;
        if (mocap_cam_record_stop(g_mo.cam, &s, &first, err, sizeof err)) {
#ifdef __ANDROID__
            s.kind = MOCAP_SRC_PHONE;
#else
            s.kind = MOCAP_SRC_WEBCAM;
#endif
            snprintf(s.device, sizeof s.device, "%s", mocap_cam_name(g_mo.cam));
            snprintf(s.name, sizeof s.name, "%s", mocap_cam_name(g_mo.cam));
            s.sync_method = MOCAP_SYNC_CLOCK; // this device's own clock: exact
            s.sync_offset = first - g_mo.rec_origin;
            s.sync_confidence = 1.0f;
            if (mw_add_source(W, &s) < 0) snprintf(g_mo.msg, sizeof g_mo.msg, "%s", TR("O take está cheio."));
        } else {
            snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
        }
        mocap_source_free(&s);
    }
    if (g_mo.server) mocap_link_record_stop(g_mo.server);
    g_mo.recording = false;
}

static void webcam_panel(App* app, float sc, bool touch) {
    if (!g_mo.listed) {
        g_mo.dev_count = mocap_cam_list(g_mo.devs, MAX_DEVS, false);
        g_mo.listed = true;
    }
    if (!mocap_cam_available() || !g_mo.dev_count) {
        igTextDisabled("%s", TR("Nenhuma câmera encontrada."));
        if (igSmallButton(TR("Procurar câmeras"))) g_mo.listed = false;
        return;
    }
    igSetNextItemWidth(260 * sc);
    if (igBeginCombo("##mo_cam", g_mo.devs[g_mo.dev_sel].name, 0)) {
        for (int i = 0; i < g_mo.dev_count; i++)
            if (igSelectable_Bool(g_mo.devs[i].name, i == g_mo.dev_sel, 0, V2(0, 0)) && !g_mo.cam) g_mo.dev_sel = i;
        igEndCombo();
    }
    igSameLine(0, 6 * sc);
    if (!g_mo.cam) {
        if (igButton(TR("Abrir câmera"), V2(0, touch ? 40 * sc : 0))) {
            const MocapCamDevice* d = &g_mo.devs[g_mo.dev_sel];
            int m = mocap_cam_pick_mode(d, 1920, 1080, 30.0);
            const MocapCamMode* md = m >= 0 && m < d->mode_count ? &d->modes[m] : NULL;
            char err[256] = "";
            g_mo.cam = mocap_cam_open(d->id, md ? md->width : 0, md ? md->height : 0, md ? md->fps : 0.0, err, sizeof err);
            if (!g_mo.cam) snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
        }
        return;
    }
    if (igButton(TR("Fechar câmera"), V2(0, touch ? 40 * sc : 0)) && !g_mo.recording) {
        mocap_cam_close(g_mo.cam);
        g_mo.cam = NULL;
        return;
    }
    if (mocap_cam_preview(g_mo.cam, 480, &g_mo.cam_rgba, &g_mo.cam_w, &g_mo.cam_h, &g_mo.cam_serial, NULL))
        tex_from_rgba(&g_mo.cam_img, g_mo.cam_rgba, g_mo.cam_w, g_mo.cam_h, "mocap://webcam");
    float pw = fminf(igGetContentRegionAvail().x, 360 * sc), ph = g_mo.cam_w > 0 ? pw * g_mo.cam_h / g_mo.cam_w : pw * 0.5625f;
    ImVec2_c p = igGetCursorScreenPos();
    draw_tex(app, &g_mo.cam_img, p.x, p.y, pw, ph);
    igDummy(V2(pw, ph));
    int w, h;
    double fps;
    mocap_cam_mode(g_mo.cam, &w, &h, &fps);
    igTextDisabled("%s: %d x %d, %.0f qps", mocap_cam_name(g_mo.cam), w, h, fps);
}

static void link_from_text(const char* link) {
    // tlender://mocap?h=<address>&p=<port>
    const char* h = strstr(link, "h=");
    const char* p = strstr(link, "p=");
    if (h) {
        h += 2;
        size_t n = strcspn(h, "&");
        if (n >= sizeof g_mo.host) n = sizeof g_mo.host - 1;
        memcpy(g_mo.host, h, n);
        g_mo.host[n] = 0;
    }
    if (p) g_mo.port = atoi(p + 2);
}

static void device_name(char* out, size_t cap) {
#ifdef __ANDROID__
    char model[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.model", model);
    snprintf(out, cap, "%s", model[0] ? model : "Tlender Mobile");
#else
    const char* h = getenv("COMPUTERNAME");
    snprintf(out, cap, "%s", h ? h : "PC");
#endif
}

static void client_connect(App* app) {
    if (g_mo.client || !g_mo.host[0]) return;
    if (!g_mo.listed) {
        g_mo.dev_count = mocap_cam_list(g_mo.devs, MAX_DEVS, false);
        g_mo.listed = true;
    }
    if (!g_mo.dev_count) {
        snprintf(g_mo.msg, sizeof g_mo.msg, "%s", TR("Nenhuma câmera encontrada."));
        return;
    }
    if (g_mo.cam && !g_mo.recording) { // the camera can only be open once: the link takes it
        mocap_cam_close(g_mo.cam);
        g_mo.cam = NULL;
    }
    char err[256] = "", dev[64], dir[1024];
    device_name(dev, sizeof dev);
    media_dir(app, dir, sizeof dir);
    tl_make_dirs(dir);
    int sel = g_mo.dev_sel;
    for (int i = 0; i < g_mo.dev_count; i++) // a phone films with its back camera
        if (g_mo.devs[i].facing == 2) {
            sel = i;
            break;
        }
    const MocapCamDevice* d = &g_mo.devs[sel];
    g_mo.client = mocap_link_client_start(g_mo.host, g_mo.port, d->id, 0, 0, 0.0, dir, dev, err, sizeof err);
    if (!g_mo.client) snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
}

// This device films for a PC (on the phone: what the PC's QR code opens)
static void client_panel(App* app, float sc, bool touch) {
    igTextWrapped("%s", TR("Este aparelho vira uma câmera do PC: o PC grava e recebe o vídeo pelo Wi-Fi, já sincronizado."));
    igSetNextItemWidth(170 * sc);
    igInputText(TR("Endereço do PC"), g_mo.host, sizeof g_mo.host, 0, NULL, NULL);
    igSameLine(0, 6 * sc);
    igSetNextItemWidth(90 * sc);
    igInputInt(TR("Porta"), &g_mo.port, 0, 0, 0);
    float bh = touch ? 44 * sc : 0;
    if (!g_mo.client) {
        if (igButton(TR("Procurar PCs na rede"), V2(0, bh))) {
            MocapLinkPeer peers[4];
            int n = mocap_link_discover(NULL, MOCAP_LINK_PORT, peers, 4, 1.5);
            if (n > 0) {
                snprintf(g_mo.host, sizeof g_mo.host, "%s", peers[0].address);
                g_mo.port = peers[0].port;
            } else {
                snprintf(g_mo.msg, sizeof g_mo.msg, "%s", TR("Nenhum PC respondeu na rede."));
            }
        }
        igSameLine(0, 6 * sc);
        igBeginDisabled(!g_mo.host[0]);
        if (igButton(TR("Ser câmera deste PC"), V2(0, bh))) client_connect(app);
        igEndDisabled();
        return;
    }
    char st[160];
    int state = mocap_link_client_state(g_mo.client, st, sizeof st);
    igText("%s", st);
    if (mocap_link_client_preview(g_mo.client, 480, &g_mo.client_rgba, &g_mo.client_w, &g_mo.client_h, &g_mo.client_serial))
        tex_from_rgba(&g_mo.client_img, g_mo.client_rgba, g_mo.client_w, g_mo.client_h, "mocap://client");
    float pw = fminf(igGetContentRegionAvail().x, 420 * sc), ph = g_mo.client_w > 0 ? pw * g_mo.client_h / g_mo.client_w : pw * 0.75f;
    ImVec2_c p = igGetCursorScreenPos();
    draw_tex(app, &g_mo.client_img, p.x, p.y, pw, ph);
    igDummy(V2(pw, ph));
    if (igButton(TR("Desconectar"), V2(0, bh)) || state == MOCAP_CLIENT_CLOSED) {
        mocap_link_client_stop(g_mo.client);
        g_mo.client = NULL;
    }
}

// The PC receives phones: the QR code with its address, the phones connected and their previews
static void phone_panel(App* app, float sc, bool touch) {
    MocapWizard* W = &g_mo.w;
    if (!g_mo.server) {
        char dir[1024], err[256] = "";
        media_dir(app, dir, sizeof dir);
        tl_make_dirs(dir);
        g_mo.server = mocap_link_server_start(MOCAP_LINK_PORT, dir, err, sizeof err);
        if (!g_mo.server) {
            snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
            g_mo.show_phone = false;
            return;
        }
        mocap_link_local_addresses(g_mo.addresses, sizeof g_mo.addresses);
        char first[64] = "", link[160];
        size_t n = strcspn(g_mo.addresses, "\r\n");
        if (n >= sizeof first) n = sizeof first - 1;
        memcpy(first, g_mo.addresses, n);
        first[n] = 0;
        snprintf(link, sizeof link, "tlender://mocap?h=%s&p=%d", first[0] ? first : "127.0.0.1", mocap_link_server_port(g_mo.server));
        g_mo.qr_ok = qr_encode_text(link, QR_ECC_MEDIUM, &g_mo.qr);
    }
    ImDrawList* dl = igGetWindowDrawList();
    if (g_mo.qr_ok) { // the QR with its quiet zone, on white
        float mod = floorf((touch ? 5.0f : 4.0f) * sc), side = (g_mo.qr.size + 8) * mod;
        ImVec2_c p = igGetCursorScreenPos();
        ImDrawList_AddRectFilled(dl, p, V2(p.x + side, p.y + side), 0xFFFFFFFF, 4.0f * sc, 0);
        for (int y = 0; y < g_mo.qr.size; y++)
            for (int x = 0; x < g_mo.qr.size; x++)
                if (qr_module(&g_mo.qr, x, y))
                    ImDrawList_AddRectFilled(dl, V2(p.x + (x + 4) * mod, p.y + (y + 4) * mod), V2(p.x + (x + 5) * mod, p.y + (y + 5) * mod),
                                             0xFF000000, 0, 0);
        igDummy(V2(side, side));
        igSameLine(0, 10 * sc);
    }
    igBeginGroup();
    igTextWrapped("%s", TR("No celular: abra a câmera e aponte para o código (ou, no Tlender Mobile, aba Mocap > Celulares > Ser câmera "
                           "deste PC). O celular e o PC na mesma rede Wi-Fi."));
    igTextDisabled(TR("Endereço: %s  porta %d"), g_mo.addresses[0] ? g_mo.addresses : "?", mocap_link_server_port(g_mo.server));
    int n = mocap_link_phone_count(g_mo.server);
    static const char* const STATES[] = { N_("conectado, acertando o relógio"), N_("pronto"), N_("gravando"),
                                          N_("enviando o vídeo"), N_("vídeo recebido"), N_("erro"), N_("desconectado") };
    if (!n) igTextDisabled("%s", TR("Nenhum celular conectado ainda."));
    for (int i = 0; i < n && i < MOCAP_LINK_MAX_PHONES; i++) {
        MocapPhoneInfo info;
        if (!mocap_link_phone_info(g_mo.server, i, &info)) continue;
        if (mocap_link_phone_preview(g_mo.server, i, &g_mo.phone_rgba[i], &g_mo.phone_w[i], &g_mo.phone_h[i], &g_mo.phone_serial[i])) {
            char path[48];
            snprintf(path, sizeof path, "mocap://phone/%d", i);
            tex_from_rgba(&g_mo.phone_img[i], g_mo.phone_rgba[i], g_mo.phone_w[i], g_mo.phone_h[i], path);
        }
        igText("%s - %s", info.name, TR(STATES[info.state >= 0 && info.state <= 6 ? info.state : 5]));
        if (info.state == MOCAP_PHONE_SENDING && info.file_total > 0)
            igProgressBar((float)((double)info.file_bytes / (double)info.file_total), V2(200 * sc, 0), NULL);
        float pw = 160 * sc, ph = g_mo.phone_w[i] > 0 ? pw * g_mo.phone_h[i] / g_mo.phone_w[i] : pw * 0.5625f;
        ImVec2_c p = igGetCursorScreenPos();
        if (draw_tex(app, &g_mo.phone_img[i], p.x, p.y, pw, ph)) igDummy(V2(pw, ph));
    }
    igEndGroup();
    if (!mw_busy(W)) { // the phones' finished recordings into the take
        int before = W->take.source_count;
        if (mocap_link_collect(g_mo.server, &W->take, W->take.clock_origin) > 0) mw_adopt(W, before);
    }
}

static void role_buttons(MocapWizard* W, int i, float cw, float sc, bool touch) {
    static const char* const roles[MOCAP_ROLE_COUNT] = { N_("Corpo"), N_("Rosto"), N_("Os dois") };
    const MocapSource* s = &W->take.sources[i];
    float bw = (cw - 8 * sc) / 3, bh = touch ? 38 * sc : 0;
    for (int r = 0; r < MOCAP_ROLE_COUNT; r++) {
        if (r) igSameLine(0, 4 * sc);
        bool on = s->role == r;
        if (on) igPushStyleColor_Vec4(ImGuiCol_Button, V4(0.28f, 0.42f, 0.7f, 1));
        igPushID_Int(r);
        if (igButton(TR(roles[r]), V2(bw, bh))) mw_set_role(W, i, r);
        igPopID();
        if (on) igPopStyleColor(1);
    }
}

static void source_card(App* app, int i, float cw, float sc, bool touch, int* remove) {
    MocapWizard* W = &g_mo.w;
    MwSource* m = &W->src[i];
    MocapSource* s = &W->take.sources[i];
    ImDrawList* dl = igGetWindowDrawList();
    igPushID_Int(i);
    igBeginGroup();
    ImVec2_c p = igGetCursorScreenPos();
    float th = cw * 9.0f / 16.0f;
    ImDrawList_AddRectFilled(dl, p, V2(p.x + cw, p.y + th), COL(30, 30, 33, 255), 6 * sc, 0);
    TlImage* t = thumb_tex(i);
    if (t && t->width > 0) { // the thumbnail fitted in the card's 16:9
        float a = (float)t->width / t->height, w = cw, h = cw / a;
        if (h > th) h = th, w = th * a;
        draw_tex(app, t, p.x + (cw - w) * 0.5f, p.y + (th - h) * 0.5f, w, h);
    }
    IconId kind_icon = s->kind == MOCAP_SRC_WEBCAM ? ICON_MOCAP_WEBCAM : (s->kind == MOCAP_SRC_PHONE ? ICON_MOCAP_PHONE : ICON_FILM);
    ImDrawList_AddRectFilled(dl, V2(p.x + 4 * sc, p.y + 4 * sc), V2(p.x + 30 * sc, p.y + 30 * sc), COL(0, 0, 0, 150), 4 * sc, 0);
    icon_draw(dl, kind_icon, p.x + 7 * sc, p.y + 7 * sc, 20 * sc, 0xFFFFFFFF);
    if (!m->analyzed) { // the analysis' progress over the picture
        float f = fminf(fmaxf(m->progress, 0.0f), 1.0f);
        ImDrawList_AddRectFilled(dl, V2(p.x, p.y + th - 5 * sc), V2(p.x + cw * f, p.y + th), COL(110, 170, 255, 255), 0, 0);
    }
    igDummy(V2(cw, th));
    igSetCursorScreenPos(V2(p.x + cw - (touch ? 40 : 28) * sc, p.y + 4 * sc));
    igBeginDisabled(mw_busy(W));
    if (ui_icon_button("##rm", ICON_CLOSE, false, TR("Tirar do take"))) *remove = i;
    igEndDisabled();
    igSetCursorScreenPos(V2(p.x, p.y + th + 4 * sc));
    igPushTextWrapPos(p.x + cw);
    igText("%s", s->name);
    double a0, a1;
    mocap_source_take_span(s, &a0, &a1);
    igTextDisabled("%d x %d, %.0f qps%s, %.1f s", s->width, s->height, s->fps_nominal, mocap_source_variable_rate(s) ? TR(" variável") : "",
                   a1 - a0);
    igPopTextWrapPos();
    igBeginDisabled(mw_busy(W));
    igPushItemWidth(cw);
    igBeginGroup();
    role_buttons(W, i, cw, sc, touch);
    igEndGroup();
    igPopItemWidth();
    igEndDisabled();
    if (m->analyzed && !m->role_user)
        igTextDisabled(TR("Sugestão automática: %s"), TR(mocap_role_label(m->suggested_role)));
    else if (!m->analyzed)
        igTextDisabled("%s", TR("Analisando..."));
    if (m->note[0]) igTextColored(V4(0.95f, 0.6f, 0.4f, 1), "%s", m->note);
    if (igTreeNodeEx_Str(TR("Ajuste fino"), 0)) {
        if (igCheckbox(TR("A câmera se move (drone, celular na mão)"), &m->moving)) W->state[MW_STEP_CALIB] = W->state[MW_STEP_CALIB] == MW_DONE ? MW_STALE : W->state[MW_STEP_CALIB];
        if (m->analyzed) igTextDisabled(TR("Pessoa em %.0f%% dos quadros, rosto com %.0f%% da altura"), m->person_frac * 100, m->face_frac * 100);
        igTextDisabled("%s", s->path);
        igTreePop();
    }
    igEndGroup();
    igPopID();
}

static void step_sources(App* app, float sc, bool touch) {
    MocapWizard* W = &g_mo.w;
    float bh = touch ? 44 * sc : 0;
    igBeginDisabled(mw_busy(W));
    if (ui_button(TR("Adicionar vídeos..."), ICON_ADD, 0)) add_videos(app);
    igEndDisabled();
    igSameLine(0, 6 * sc);
    if (igButton(g_mo.show_webcam ? TR("Webcam ▾") : TR("Webcam"), V2(0, bh))) g_mo.show_webcam = !g_mo.show_webcam;
    igSameLine(0, 6 * sc);
    if (igButton(g_mo.show_phone ? TR("Celulares ▾") : TR("Celulares"), V2(0, bh))) g_mo.show_phone = !g_mo.show_phone;
    bool live = g_mo.cam || (g_mo.server && mocap_link_phone_count(g_mo.server) > 0);
    if (live) {
        igSameLine(0, 12 * sc);
        if (!g_mo.recording) {
            igPushStyleColor_Vec4(ImGuiCol_Button, V4(0.7f, 0.18f, 0.16f, 1));
            if (ui_button(TR("Gravar"), ICON_REC, 0)) record(app, true);
            igPopStyleColor(1);
        } else {
            if (ui_button(TR("Parar"), ICON_STOP, 0)) record(app, false);
            igSameLine(0, 6 * sc);
            igTextColored(V4(1, 0.4f, 0.35f, 1), TR("Gravando: %.1f s"), tl_time_seconds() - g_mo.rec_origin);
        }
    }
    if (!W->take.source_count && !g_mo.show_webcam && !g_mo.show_phone)
        igTextDisabled("%s", TR("Arraste vídeos para cá, ou use a Webcam e o Celular para gravar agora."));
    if (g_mo.show_webcam && igCollapsingHeader_TreeNodeFlags(TR("Webcam deste aparelho"), ImGuiTreeNodeFlags_DefaultOpen)) webcam_panel(app, sc, touch);
    if (g_mo.show_phone) {
#ifdef __ANDROID__
        if (igCollapsingHeader_TreeNodeFlags(TR("Ser câmera de um PC"), ImGuiTreeNodeFlags_DefaultOpen)) client_panel(app, sc, touch);
        if (igCollapsingHeader_TreeNodeFlags(TR("Celulares que filmam para este aparelho"), 0)) phone_panel(app, sc, touch);
#else
        if (igCollapsingHeader_TreeNodeFlags(TR("Celulares que filmam para este PC"), ImGuiTreeNodeFlags_DefaultOpen)) phone_panel(app, sc, touch);
        if (igCollapsingHeader_TreeNodeFlags(TR("Ser câmera de um PC"), 0)) client_panel(app, sc, touch);
#endif
    }
    if (!mocap_models_ready(W->set.set) && W->state[MW_STEP_SOURCES] == MW_FAILED) {
        const MocapModelsJob* job = mocap_models_job();
        bool running = tl_atomic_load((volatile int32_t*)&job->running) != 0;
        igTextColored(V4(1, 0.75f, 0.35f, 1), "%s", TR("As redes do mocap ainda não foram baixadas (só na primeira vez)."));
        if (running) {
            float f = job->total ? (float)((double)job->done / (double)job->total) : 0.0f;
            char ov[160];
            snprintf(ov, sizeof ov, TR("Baixando %d de %d: %s"), job->index + 1, job->count, job->current ? job->current->name : "");
            igProgressBar(f, V2(320 * sc, 0), ov);
        } else if (igButton(TR("Baixar modelos"), V2(0, bh))) {
            mocap_models_start(W->set.set);
            g_mo.models_wait = true;
        }
        if (job->error[0]) igTextColored(V4(0.95f, 0.45f, 0.4f, 1), "%s", job->error);
    }
    igSpacing();
    // the cards: as many columns as fit (one on a phone)
    float avail = igGetContentRegionAvail().x, gap = 10 * sc;
    float cw = touch ? 300 * sc : 250 * sc;
    int cols = (int)((avail + gap) / (cw + gap));
    if (cols < 1) cols = 1, cw = avail;
    int remove = -1;
    for (int i = 0; i < W->take.source_count; i++) {
        if (i % cols) igSameLine(0, gap);
        source_card(app, i, cw, sc, touch, &remove);
    }
    if (remove >= 0) {
        image_data_free(&g_mo.thumb[remove]);
        memset(&g_mo.thumb[remove], 0, sizeof g_mo.thumb[remove]);
        mw_remove_source(W, remove);
        forget_textures();
    }
}

// --- 2. Sincronizar ----------------------------------------------------------------------------------------------------
static void step_sync(App* app, float sc, bool touch) {
    MocapWizard* W = &g_mo.w;
    ImDrawList* dl = igGetWindowDrawList();
    float bh = touch ? 42 * sc : 0;
    igBeginDisabled(mw_busy(W) || !W->take.source_count);
    if (ui_button(TR("Marcar palma"), ICON_MARKER, 0)) {
        mw_mark_clap(W, W->time);
        mw_start(W, MW_JOB_SYNC);
    }
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        igSetTooltip("%s", TR("Ponha o cursor no instante de uma palma (ou de um flash) e marque: as fontes se alinham nele."));
    igSameLine(0, 6 * sc);
    if (igButton(TR("Sincronizar de novo"), V2(0, bh))) mw_start(W, MW_JOB_SYNC);
    igSameLine(0, 6 * sc);
    if (igButton(TR("Limpar marcas"), V2(0, bh))) mw_clear_marks(W);
    igEndDisabled();
    igTextDisabled("%s", TR("Arraste uma fonte para corrigir à mão; clique na régua para mover o cursor."));
    double t0, t1;
    span(&t0, &t1);
    double pad = (t1 - t0) * 0.03;
    t0 -= pad, t1 += pad;
    float avail = igGetContentRegionAvail().x, label_w = (touch ? 150 : 170) * sc, lane = (touch ? 58 : 46) * sc;
    float x0 = igGetCursorScreenPos().x + label_w, tw = avail - label_w;
    // the ruler
    ImVec2_c rp = igGetCursorScreenPos();
    igSetCursorScreenPos(V2(x0, rp.y));
    igInvisibleButton("##ruler", V2(tw, 18 * sc), 0);
    ImGuiIO* io = igGetIO_Nil();
    if (igIsItemActive()) W->time = t0 + (double)((io->MousePos.x - x0) / tw) * (t1 - t0), g_mo.playing = false;
    ImDrawList_AddRectFilled(dl, V2(x0, rp.y), V2(x0 + tw, rp.y + 18 * sc), COL(44, 45, 50, 255), 0, 0);
    double step = (t1 - t0) > 30 ? 5.0 : ((t1 - t0) > 8 ? 1.0 : 0.5);
    for (double t = ceil(t0 / step) * step; t <= t1; t += step) {
        float x = x0 + (float)((t - t0) / (t1 - t0)) * tw;
        ImDrawList_AddLine(dl, V2(x, rp.y + 10 * sc), V2(x, rp.y + 18 * sc), COL(140, 140, 145, 255), 1.0f);
        char lb[16];
        snprintf(lb, sizeof lb, "%.4g", t);
        ImDrawList_AddText_Vec2(dl, V2(x + 2, rp.y), COL(160, 160, 165, 255), lb, NULL);
    }
    // the lanes
    for (int i = 0; i < W->take.source_count; i++) {
        MocapSource* s = &W->take.sources[i];
        MwSource* m = &W->src[i];
        ImVec2_c lp = igGetCursorScreenPos();
        igPushID_Int(i);
        // the label: name, method, confidence
        ImDrawList_AddRectFilled(dl, lp, V2(lp.x + label_w - 4 * sc, lp.y + lane - 3 * sc), COL(46, 47, 52, 255), 4 * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(lp.x + 6 * sc, lp.y + 4 * sc), 0xFFFFFFFF, s->name, NULL);
        char info[96];
        bool ref = W->sync && W->sync->reference == i;
        snprintf(info, sizeof info, "%s%s", ref ? TR("referência") : TR(mocap_sync_method_label(s->sync_method)), m->manual ? " *" : "");
        ImDrawList_AddText_Vec2(dl, V2(lp.x + 6 * sc, lp.y + 4 * sc + igGetTextLineHeight()), COL(170, 170, 175, 255), info, NULL);
        float conf = ref ? 1.0f : s->sync_confidence; // the confidence as a small bar
        ImDrawList_AddRectFilled(dl, V2(lp.x + 6 * sc, lp.y + lane - 9 * sc), V2(lp.x + label_w - 12 * sc, lp.y + lane - 6 * sc), COL(30, 30, 33, 255), 0, 0);
        ImDrawList_AddRectFilled(dl, V2(lp.x + 6 * sc, lp.y + lane - 9 * sc),
                                 V2(lp.x + 6 * sc + (label_w - 18 * sc) * fminf(fmaxf(conf, 0.0f), 1.0f), lp.y + lane - 6 * sc),
                                 conf > 0.6f ? COL(80, 185, 95, 255) : (conf > 0.3f ? COL(230, 170, 60, 255) : COL(220, 80, 70, 255)), 0, 0);
        // the bar of the source on the take's clock
        double a, b;
        mocap_source_take_span(s, &a, &b);
        float xa = x0 + (float)((a - t0) / (t1 - t0)) * tw, xb = x0 + (float)((b - t0) / (t1 - t0)) * tw;
        igSetCursorScreenPos(V2(x0, lp.y));
        igInvisibleButton("##lane", V2(tw, lane - 3 * sc), 0);
        if (igIsItemActive() && !mw_busy(W) && fabsf(io->MouseDelta.x) > 0) {
            mw_nudge_sync(W, i, (double)io->MouseDelta.x / tw * (t1 - t0)); // dragged: this source by hand
        } else if (igIsItemClicked(0)) {
            W->time = t0 + (double)((io->MousePos.x - x0) / tw) * (t1 - t0);
        }
        ImU32 body = s->role == MOCAP_ROLE_FACE ? COL(150, 90, 170, 255) : (s->role == MOCAP_ROLE_BOTH ? COL(80, 120, 160, 255) : COL(70, 110, 90, 255));
        ImDrawList_AddRectFilled(dl, V2(xa, lp.y), V2(xb, lp.y + lane - 3 * sc), body, 4 * sc, 0);
        ImDrawList_PushClipRect(dl, V2(xa, lp.y), V2(xb, lp.y + lane), true);
        float mid = lp.y + (lane - 3 * sc) * 0.5f, amp = (lane - 3 * sc) * 0.45f;
        if (m->wave && m->wave_count > 1) { // the sound's envelope, mirrored
            int px_step = 2;
            for (float x = fmaxf(xa, x0); x < fminf(xb, x0 + tw); x += px_step) {
                double t = t0 + (double)((x - x0) / tw) * (t1 - t0);
                double ls = mocap_source_local_time(s, t);
                int k = (int)(ls * m->wave_rate);
                if (k < 0 || k >= m->wave_count) continue;
                float v = m->wave[k] * amp;
                ImDrawList_AddLine(dl, V2(x, mid - v), V2(x, mid + v), COL(200, 230, 210, 140), 1.0f);
            }
        }
        if (m->motion && s->frame_count > 1) { // the motion, a line on top
            ImVec2_c prev = V2(0, 0);
            bool has = false;
            int every = s->frame_count > 2000 ? s->frame_count / 1000 : 1;
            for (int k = 0; k < s->frame_count; k += every) {
                double t = mocap_source_take_time(s, k);
                ImVec2_c q = V2(x0 + (float)((t - t0) / (t1 - t0)) * tw, mid + amp - m->motion[k] * 2 * amp);
                if (has) ImDrawList_AddLine(dl, prev, q, COL(255, 210, 90, 220), 1.5f);
                prev = q, has = true;
            }
        }
        if (m->has_mark) {
            double tm = s->sync_offset + s->sync_scale * m->mark_t;
            float x = x0 + (float)((tm - t0) / (t1 - t0)) * tw;
            ImDrawList_AddTriangleFilled(dl, V2(x - 5 * sc, lp.y), V2(x + 5 * sc, lp.y), V2(x, lp.y + 8 * sc), COL(255, 255, 255, 255));
        }
        ImDrawList_PopClipRect(dl);
        igPopID();
        igSetCursorScreenPos(V2(lp.x, lp.y + lane));
    }
    float px = x0 + (float)((W->time - t0) / (t1 - t0)) * tw;
    ImDrawList_AddLine(dl, V2(px, rp.y), V2(px, igGetCursorScreenPos().y), COL(255, 255, 255, 230), 1.5f);
    igDummy(V2(1, 4 * sc));
    transport(app, sc);
    // the frames at the cursor, side by side: a clap or a flash shows on all of them at once
    float fw = touch ? 200 * sc : 160 * sc, gap = 8 * sc;
    int cols = (int)((avail + gap) / (fw + gap));
    if (cols < 1) cols = 1;
    for (int i = 0, c = 0; i < W->take.source_count; i++) {
        const MocapSource* s = &W->take.sources[i];
        float fh = s->width > 0 ? fw * s->height / s->width : fw * 0.5625f;
        if (c++ % cols) igSameLine(0, gap);
        ImVec2_c p = igGetCursorScreenPos();
        ImDrawList_AddRectFilled(dl, p, V2(p.x + fw, p.y + fh), COL(20, 20, 22, 255), 3 * sc, 0);
        TlImage* f = frame_tex(i, W->time);
        if (f) draw_tex(app, f, p.x, p.y, fw, fh);
        igDummy(V2(fw, fh));
    }
    if (igTreeNodeEx_Str(TR("Ajuste fino"), 0)) {
        for (int i = 0; i < W->take.source_count; i++) {
            MocapSource* s = &W->take.sources[i];
            igPushID_Int(i);
            float ms = (float)(s->sync_offset * 1000.0);
            igSetNextItemWidth(140 * sc);
            if (igDragFloat(s->name, &ms, 1.0f, -600000.0f, 600000.0f, TR("%.1f ms"), 0) && !mw_busy(W))
                mw_nudge_sync(W, i, ms / 1000.0 - s->sync_offset);
            igSameLine(0, 10 * sc);
            igTextDisabled(TR("deriva %+.0f ppm"), (s->sync_scale - 1.0) * 1e6);
            igPopID();
        }
        igTreePop();
    }
}

// --- 3. Calibrar ----------------------------------------------------------------------------------------------------------
static void step_calib(App* app, float sc, bool touch) {
    MocapWizard* W = &g_mo.w;
    float avail = igGetContentRegionAvail().x;
    bool narrow = avail < 700 * sc;
    float vw = narrow ? avail : avail * 0.62f, vh = fminf(vw * 0.68f, igGetContentRegionAvail().y - 10 * sc);
    if (vh < 220 * sc) vh = 220 * sc;
    draw_scene3(app, vw, vh, true);
    if (!narrow) igSameLine(0, 10 * sc);
    igBeginGroup();
    static const char* const modes[] = { "", N_("Várias câmeras: calibradas pelo ator"), N_("Uma câmera: resolvida junto com o rastreio"),
                                         N_("Só o rosto") };
    if (W->mode > 0 && W->mode < 4) igText("%s", TR(modes[W->mode]));
    for (int i = 0; i < W->take.source_count; i++) {
        if (!W->cam_ok[i]) continue;
        const MocapCamCalib* c = &W->cam[i];
        double R[9], t[3], C[3];
        mocap_cam_pose_at(c, 0, R, t);
        mocap_cam_center(c, 0, C);
        igBulletText(TR("%s: lente %.0f px, a %.1f m do centro, %.1f m de altura%s"), W->take.sources[i].name, c->f,
                     sqrt(C[0] * C[0] + C[1] * C[1]), C[2], c->moving ? TR(" (se move)") : "");
    }
    igSpacing();
    bool autoh = W->set.actor_height <= 0;
    igBeginDisabled(mw_busy(W));
    if (igCheckbox(TR("Altura do ator automática"), &autoh)) {
        W->set.actor_height = autoh ? 0.0f : (W->found_height > 0 ? W->found_height : 1.75f);
        if (W->state[MW_STEP_CALIB] == MW_DONE) W->state[MW_STEP_CALIB] = MW_STALE;
    }
    if (!autoh) {
        igSetNextItemWidth(140 * sc);
        if (igDragFloat(TR("Altura do ator (m)"), &W->set.actor_height, 0.01f, 0.5f, 2.5f, "%.2f", 0) && W->state[MW_STEP_CALIB] == MW_DONE)
            W->state[MW_STEP_CALIB] = MW_STALE;
    }
    igTextDisabled("%s", TR("A altura dá a escala do mundo; sem ela, 1,75 m."));
    if (igButton(TR("Calibrar de novo"), V2(0, touch ? 42 * sc : 0))) mw_start(W, MW_JOB_CALIB);
    if (igTreeNodeEx_Str(TR("Ajuste fino"), 0)) {
        igSetNextItemWidth(140 * sc);
        igDragFloat(TR("Campo de visão de uma câmera (graus)"), &W->set.hfov_deg, 0.5f, 20.0f, 120.0f, "%.0f", 0);
        for (int i = 0; i < W->take.source_count; i++) {
            igPushID_Int(i);
            igCheckbox(W->take.sources[i].name, &W->src[i].moving);
            igSameLine(0, 6 * sc);
            igTextDisabled("%s", TR("se move"));
            igPopID();
        }
        igTextDisabled("%s", TR("Folha ChArUco: ainda não (a calibração pelo corpo do ator já basta para o rastreio)."));
        igTreePop();
    }
    igEndDisabled();
    igEndGroup();
}

// --- 4. Rastrear ------------------------------------------------------------------------------------------------------
static int pv_build(void* arg) {
    (void)arg;
    char err[256] = "";
    MfPreview* p = mf_preview_new(err, sizeof err);
    g_mo.pv = p;
    tl_atomic_store(&g_mo.pv_state, p ? 2 : 3);
    return 0;
}

// The tracked face on a head: the bench's sculpted head with the 52 values of this moment (a side x side square)
static void face_preview(App* app, float side, float sc) {
    MocapWizard* W = &g_mo.w;
    if (W->face.frames < 1) return;
    int st = tl_atomic_load(&g_mo.pv_state);
    if (st == 0) {
        tl_atomic_store(&g_mo.pv_state, 1);
        g_mo.pv_thread = tl_thread_start(pv_build, NULL);
        if (!g_mo.pv_thread) pv_build(NULL);
        st = tl_atomic_load(&g_mo.pv_state);
    }
    if (st >= 2 && g_mo.pv_thread) {
        tl_thread_join(g_mo.pv_thread);
        g_mo.pv_thread = NULL;
    }
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList_AddRectFilledMultiColor(dl, p, V2(p.x + side, p.y + side), COL(58, 62, 70, 255), COL(58, 62, 70, 255), COL(30, 32, 36, 255),
                                       COL(30, 32, 36, 255));
    int k = face_frame(W, W->time);
    const char* msg = NULL;
    if (st == 1) msg = TR("Montando a prévia do rosto...");
    else if (st == 3) msg = TR("A prévia do rosto não pôde ser montada.");
    else if (k < 0) msg = TR("Rosto: sem rosto neste instante.");
    int n = (int)fminf(side, 320.0f);
    if (st == 2 && g_mo.pv && n >= 32) {
        int key = (k < 0 ? 0 : k) * 2 + (g_mo.pv_still ? 1 : 0);
        if (key != g_mo.pv_key || n != g_mo.pv_size || !g_mo.pv_img.texels) {
            if (n != g_mo.pv_size) free(g_mo.pv_rgba), g_mo.pv_rgba = malloc((size_t)n * n * 4);
            if (g_mo.pv_rgba) {
                const float* v = k >= 0 ? &W->face.arkit[(size_t)k * 52] : NULL;
                const float* R = k >= 0 && !g_mo.pv_still && W->face.fr ? W->face.fr[k].R : NULL;
                mf_preview_render(g_mo.pv, v, R, n, n, g_mo.pv_rgba);
                tex_from_rgba(&g_mo.pv_img, g_mo.pv_rgba, n, n, "mocap://face_preview");
                g_mo.pv_key = key, g_mo.pv_size = n;
            }
        }
        draw_tex(app, &g_mo.pv_img, p.x, p.y, side, side);
    }
    if (msg) ImDrawList_AddText_Vec2(dl, V2(p.x + 8 * sc, p.y + 6 * sc), COL(230, 230, 230, 255), msg, NULL);
    igDummy(V2(side, side));
    igCheckbox(TR("Cabeça parada"), &g_mo.pv_still);
    igSameLine(0, 10 * sc);
    igCheckbox(TR("Malha no vídeo"), &g_mo.face_mesh);
}

static void face_bars(float w, float sc) {
    MocapWizard* W = &g_mo.w;
    MwFace* f = &W->face;
    if (f->frames < 1) return;
    int k = (int)floor((W->time - f->t0) * f->rate + 0.5);
    if (k < 0 || k >= f->frames || !f->ok[k]) {
        igTextDisabled("%s", TR("Rosto: sem rosto neste instante."));
        return;
    }
    // the strongest shapes now
    int idx[52];
    for (int i = 0; i < 52; i++) idx[i] = i;
    const float* v = &f->arkit[(size_t)k * 52];
    for (int i = 0; i < 6; i++)
        for (int j = i + 1; j < 52; j++)
            if (v[idx[j]] > v[idx[i]]) {
                int t = idx[i];
                idx[i] = idx[j], idx[j] = t;
            }
    igText(TR("Rosto (%s):"), f->source >= 0 ? W->take.sources[f->source].name : "");
    for (int i = 0; i < 6; i++) {
        char ov[64];
        snprintf(ov, sizeof ov, "%s %.2f", face_arkit_name(idx[i]), v[idx[i]]);
        igProgressBar(v[idx[i]], V2(w, 14 * sc), ov);
    }
}

static void step_track(App* app, float sc, bool touch) {
    MocapWizard* W = &g_mo.w;
    float avail = igGetContentRegionAvail().x;
    bool narrow = avail < 760 * sc;
    float lw = narrow ? avail : avail * 0.58f, gap = 8 * sc;
    // the videos with their points
    igBeginGroup();
    int shown = 0;
    for (int i = 0; i < W->take.source_count; i++) shown += W->src[i].analyzed;
    int cols = shown <= 1 ? 1 : (shown <= 4 ? 2 : 3);
    float fw = (lw - gap * (cols - 1)) / cols;
    ImDrawList* dl = igGetWindowDrawList();
    for (int i = 0, c = 0; i < W->take.source_count; i++) {
        if (!W->src[i].analyzed) continue;
        const MocapSource* s = &W->take.sources[i];
        float fh = s->width > 0 ? fw * s->height / s->width : fw * 0.5625f;
        if (c++ % cols) igSameLine(0, gap);
        ImVec2_c p = igGetCursorScreenPos();
        ImDrawList_AddRectFilled(dl, p, V2(p.x + fw, p.y + fh), COL(20, 20, 22, 255), 3 * sc, 0);
        TlImage* f = frame_tex(i, W->time);
        if (f) draw_tex(app, f, p.x, p.y, fw, fh);
        draw_overlay(i, mw_source_frame(W, i, W->time), p.x, p.y, fw, fh);
        ImDrawList_AddText_Vec2(dl, V2(p.x + 4, p.y + 2), 0xFFFFFFFF, s->name, NULL);
        igDummy(V2(fw, fh));
    }
    igEndGroup();
    if (!narrow) igSameLine(0, gap);
    igBeginGroup();
    float rw = narrow ? avail : avail - lw - gap;
    if (W->mode == MW_MODE_FACE_ONLY) { // only a face: the face preview big, the bars under it
        face_preview(app, fminf(rw, 420 * sc), sc);
        face_bars(rw, sc);
    } else {
        draw_scene3(app, rw, fminf(rw * 0.95f, 520 * sc), W->mode == MW_MODE_MULTI);
        if (W->face.frames > 0) { // the face beside its strongest shapes
            float side = fminf(rw * 0.45f, 240 * sc);
            igBeginGroup();
            face_preview(app, side, sc);
            igEndGroup();
            igSameLine(0, 8 * sc);
            igBeginGroup();
            face_bars(rw - side - 8 * sc, sc);
            igEndGroup();
        }
    }
    igEndGroup();
    transport(app, sc);
    quality_bar(app, avail, (touch ? 26 : 18) * sc, false);
    igTextDisabled("%s", TR("Verde: bom. Amarelo: razoável. Vermelho: ruim (passe o mouse para ver o motivo)."));
    if (igTreeNodeEx_Str(TR("Ajuste fino"), 0)) {
        igBeginDisabled(mw_busy(W));
        static const char* const sets[2] = { N_("Alta qualidade (depois de gravar)"), N_("Rápido (redes leves)") };
        int q = W->set.set == MOCAP_SET_LIVE ? 1 : 0;
        igSetNextItemWidth(260 * sc);
        if (igBeginCombo(TR("Redes"), TR(sets[q]), 0)) {
            for (int k = 0; k < 2; k++)
                if (igSelectable_Bool(TR(sets[k]), k == q, 0, V2(0, 0))) {
                    W->set.set = k ? MOCAP_SET_LIVE : MOCAP_SET_HIGH;
                    for (int i = 0; i < W->take.source_count; i++) W->src[i].analyzed = false; // analyzed again with these
                    W->state[MW_STEP_SOURCES] = MW_TODO;
                }
            igEndCombo();
        }
        igSetNextItemWidth(160 * sc);
        if (igDragFloat(TR("Suavização do esqueleto (ms)"), &W->set.smooth_ms, 1.0f, 10.0f, 300.0f, "%.0f", 0) && W->state[MW_STEP_TRACK] == MW_DONE)
            W->state[MW_STEP_TRACK] = MW_STALE;
        static const char* const offs[3] = { N_("Automático (segura até 2 s, depois T-pose)"), N_("Segurar a pose vista antes ou depois"),
                                             N_("Sempre a T-pose") };
        int om = W->set.offscreen >= 0 && W->set.offscreen < 3 ? W->set.offscreen : 0;
        igSetNextItemWidth(300 * sc);
        if (igBeginCombo(TR("Partes fora do quadro"), TR(offs[om]), 0)) {
            for (int k = 0; k < 3; k++)
                if (igSelectable_Bool(TR(offs[k]), k == om, 0, V2(0, touch ? 36 * sc : 0)) && k != om) {
                    W->set.offscreen = k;
                    if (W->state[MW_STEP_TRACK] == MW_DONE) W->state[MW_STEP_TRACK] = MW_STALE;
                }
            igEndCombo();
        }
        igCheckbox(TR("Dedos"), &W->set.hands);
        igSameLine(0, 10 * sc);
        igCheckbox(TR("Rosto"), &W->set.face);
        // Claude (mocap_claude.h): the key frames checked in the cloud, one camera only
        if (W->mode == MW_MODE_MONO) {
            igSameLine(0, 10 * sc);
            if (igCheckbox(TR("Conferir com o Claude"), &W->set.claude) && W->state[MW_STEP_TRACK] == MW_DONE)
                W->state[MW_STEP_TRACK] = MW_STALE;
            if (igIsItemHovered(0))
                igSetTooltip("%s", TR("Envia até 96 quadros reduzidos do vídeo ao Claude (Anthropic) para conferir para onde o ator "
                                      "está virado e o que aparece no quadro. Precisa de internet e da sua chave da API; cobra na "
                                      "sua conta da Anthropic."));
            if (W->set.claude && !mocap_claude_key()[0]) {
                static char key[256];
                igSetNextItemWidth(300 * sc);
                igInputText(TR("Chave da API do Claude"), key, sizeof key, ImGuiInputTextFlags_Password, NULL, NULL);
                igSameLine(0, 6 * sc);
                if (igButton(TR("Salvar a chave"), V2(0, 0)) && key[0]) {
                    mocap_claude_set_key(key);
                    memset(key, 0, sizeof key);
                }
            }
        }
        if (igButton(TR("Rastrear de novo"), V2(0, touch ? 42 * sc : 0))) mw_start(W, MW_JOB_TRACK);
        igEndDisabled();
        igTreePop();
    }
}

// --- 5. Limpar -------------------------------------------------------------------------------------------------------
static void step_clean(App* app, float sc, bool touch) {
    MocapWizard* W = &g_mo.w;
    float avail = igGetContentRegionAvail().x;
    bool narrow = avail < 760 * sc;
    float vw = narrow ? avail : avail * 0.6f;
    draw_scene3(app, vw, fminf(vw * 0.62f, 480 * sc), false);
    if (!narrow) igSameLine(0, 10 * sc);
    igBeginGroup();
    MwxCleanOptions* o = &W->clean_opt;
    float bh = touch ? 42 * sc : 0;
    igBeginDisabled(mw_busy(W));
    igSetNextItemWidth(180 * sc);
    igSliderFloat(TR("Suavizar"), &o->smooth, 0.0f, 1.0f, "%.2f", 0);
    igCheckbox(TR("Preservar os golpes (impactos)"), &o->keep_impacts);
    igCheckbox(TR("Travar os pés no chão"), &o->lock_feet);
    igCheckbox(TR("Travar as mãos paradas"), &o->lock_hands);
    igCheckbox(TR("Física leve (equilíbrio, sem atravessar o chão)"), &o->physics);
    if (ui_button(TR("Limpar o movimento"), ICON_MOCAP_CLEAN, 0)) {
        W->clean_span[0] = W->clean_span[1] = 0;
        mw_start(W, MW_JOB_CLEAN);
    }
    igSameLine(0, 8 * sc);
    igCheckbox(TR("Antes e depois"), &g_mo.before_after);
    igSeparator();
    igTextWrapped("%s", TR("Corrigir um trecho: arraste na barra de qualidade com Shift (no toque, só arraste) para marcar o trecho."));
    bool has_sel = g_mo.sel1 - g_mo.sel0 > 0.05;
    igBeginDisabled(!has_sel);
    if (igButton(TR("Refazer só este trecho"), V2(0, bh))) {
        W->clean_span[0] = g_mo.sel0, W->clean_span[1] = g_mo.sel1;
        mw_start(W, MW_JOB_CLEAN);
    }
    igSameLine(0, 6 * sc);
    if (igButton(TR("Ponte sobre o trecho"), V2(0, bh))) {
        if (W->clean.frames < 2) mw_motion_copy(&W->clean, &W->motion);
        if (mwx_fix_span(&W->clean, g_mo.sel0, g_mo.sel1, MWX_FIX_BRIDGE)) W->state[MW_STEP_CLEAN] = MW_DONE;
    }
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Liga o começo e o fim do trecho suavemente: para um momento ruim curto."));
    igSameLine(0, 6 * sc);
    if (igButton(TR("Suavizar o trecho"), V2(0, bh))) {
        if (W->clean.frames < 2) mw_motion_copy(&W->clean, &W->motion);
        if (mwx_fix_span(&W->clean, g_mo.sel0, g_mo.sel1, MWX_FIX_SMOOTH)) W->state[MW_STEP_CLEAN] = MW_DONE;
    }
    igEndDisabled();
    if (has_sel) igTextDisabled(TR("Trecho: %.2f s a %.2f s"), g_mo.sel0, g_mo.sel1);
    igTextDisabled(TR("Limpeza: %s"), mwx_clean_backend());
    igEndDisabled();
    igEndGroup();
    transport(app, sc);
    quality_bar(app, avail, (touch ? 30 : 20) * sc, true);
}

// --- 6. Aplicar ------------------------------------------------------------------------------------------------------
static void save_take_dialog(App* app) {
    MocapWizard* W = &g_mo.w;
    char path[1024];
    if (!W->take.path[0]) {
        char dir[1024];
        media_dir(app, dir, sizeof dir); // makes the default path
    }
    snprintf(path, sizeof path, "%s", W->take.path);
    if (!platform_file_dialog_ext(app->window, true, TR("Take de mocap"), "tlmocap", path, sizeof path)) return;
    char err[256] = "";
    if (!mw_save_take(W, path, err, sizeof err)) {
        snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
        return;
    }
    if (mocap_refs_add(&app->scene.mocap_takes, W->take.name, path) >= 0) undo_push(app, N_("Take de mocap na cena"));
    snprintf(g_mo.msg, sizeof g_mo.msg, TR("Take salvo: %s"), path);
}

static void step_apply(App* app, float sc, bool touch) {
    MocapWizard* W = &g_mo.w;
    Scene* s = &app->scene;
    MwxTarget bt[64], ft[64];
    int nb = mwx_targets(s, bt, 64), nf = mwx_face_targets(s, ft, 64);
    if (g_mo.body_target >= nb) g_mo.body_target = 0;
    if (g_mo.face_target >= nf) g_mo.face_target = -1;
    if (g_mo.face_target < 0 && nf > 0 && W->face.frames > 0) g_mo.face_target = 0;
    const MwMotion* m = mw_result(W);
    float bh = touch ? 46 * sc : 0, cw = fminf(igGetContentRegionAvail().x, 520 * sc);
    igText("%s", TR("Corpo"));
    if (m->frames < 2) igTextDisabled("%s", TR("Sem corpo rastreado."));
    else {
        igSetNextItemWidth(cw);
        char prev[200];
        if (g_mo.body_target >= 0 && g_mo.body_target < nb) snprintf(prev, sizeof prev, "%s  (%s)", bt[g_mo.body_target].name, bt[g_mo.body_target].detail);
        else snprintf(prev, sizeof prev, "%s", TR("Não aplicar"));
        if (igBeginCombo("##mo_body", prev, 0)) {
            if (igSelectable_Bool(TR("Não aplicar"), g_mo.body_target < 0, 0, V2(0, 0))) g_mo.body_target = -1;
            for (int i = 0; i < nb; i++) {
                char t[200];
                snprintf(t, sizeof t, "%s  (%s)", bt[i].name, bt[i].detail);
                igPushID_Int(i);
                if (igSelectable_Bool(t, i == g_mo.body_target, 0, V2(0, touch ? 36 * sc : 0))) g_mo.body_target = i;
                igPopID();
            }
            igEndCombo();
        }
        igTextDisabled(TR("%d quadros a %.0f qps%s"), m->frames, m->rate, m == &W->clean ? TR(", limpo") : "");
        if (m->hands) igCheckbox(TR("Dedos"), &g_mo.fingers);
    }
    igSpacing();
    igText("%s", TR("Rosto"));
    if (W->face.frames < 1) igTextDisabled("%s", TR("Sem rosto rastreado."));
    else if (!nf) igTextDisabled("%s", TR("Nenhuma malha com as formas ARKit na cena (o esqueleto pronto com rosto vem no MC10)."));
    else {
        igSetNextItemWidth(cw);
        char prev[200];
        if (g_mo.face_target >= 0) snprintf(prev, sizeof prev, "%s  (%s)", ft[g_mo.face_target].name, ft[g_mo.face_target].detail);
        else snprintf(prev, sizeof prev, "%s", TR("Não aplicar"));
        if (igBeginCombo("##mo_face", prev, 0)) {
            if (igSelectable_Bool(TR("Não aplicar"), g_mo.face_target < 0, 0, V2(0, 0))) g_mo.face_target = -1;
            for (int i = 0; i < nf; i++) {
                char t[200];
                snprintf(t, sizeof t, "%s  (%s)", ft[i].name, ft[i].detail);
                igPushID_Int(100 + i);
                if (igSelectable_Bool(t, i == g_mo.face_target, 0, V2(0, touch ? 36 * sc : 0))) g_mo.face_target = i;
                igPopID();
            }
            igEndCombo();
        }
    }
    igSpacing();
    { // the layers for the polish
        bool polish = !g_mo.no_polish, fewer = !g_mo.all_keys;
        if (igCheckbox(TR("Camada de ajustes por cima (polish)"), &polish)) g_mo.no_polish = !polish;
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Uma camada aditiva vazia acima da do mocap, já ativa: o que você mudar à mão vai para ela e o mocap fica "
                                  "embaixo intacto. A camada do mocap também pode ser editada: selecione-a no editor de camadas."));
        if (igCheckbox(TR("Menos chaves na camada do mocap"), &fewer)) g_mo.all_keys = !fewer;
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Chaves só onde o movimento pede (cada osso as suas), em vez de uma por quadro, e o tremor do vídeo "
                                  "sai: fica fácil apagar, mover ou criar chaves na base."));
    }
    igSpacing();
    const char* why = NULL;
    bool can = mw_can_run(W, MW_STEP_APPLY, &why) && !mw_busy(W);
    igBeginDisabled(!can);
    igPushStyleColor_Vec4(ImGuiCol_Button, V4(0.22f, 0.45f, 0.3f, 1));
    if (ui_button(TR("Aplicar numa camada nova"), ICON_MOCAP_APPLY, 0)) {
        char err[256] = "";
        if (ui_mocap_apply_chosen(app, err, sizeof err)) g_mo.msg[0] = 0;
        else snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
    }
    igPopStyleColor(1);
    igEndDisabled();
    if (!can && why) igTextDisabled("%s", TR(why));
    igSameLine(0, 8 * sc);
    if (igButton(TR("Salvar o take..."), V2(0, bh))) save_take_dialog(app);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("O take original (fontes, sincronia e resultados) num .tlmocap, para aplicar de novo em outro personagem."));
    igTextDisabled(TR("Aplicação: %s"), mwx_apply_backend());
    if (W->has_applied) igTextColored(V4(0.55f, 0.85f, 0.55f, 1), "%s", W->applied.message);
}

// --- The editor ---------------------------------------------------------------------------------------------------------
void ui_draw_mocap(App* app, float x, float y, float w, float h) {
    ensure();
    if (!ui_area_begin(TR("Mocap"), "mocap", x, y, w, h, AREA_WIN)) {
        ui_area_end();
        return;
    }
    float sc = app->ui_scale;
    bool touch = touch_ui(app);
    ui_area_header(app, TR("Mocap"));
    igSameLine(0, 12 * sc);
    MocapWizard* W = &g_mo.w;
    igBeginDisabled(mw_busy(W) || g_mo.recording);
    if (igSmallButton(TR("Novo take"))) {
        mw_reset(W);
        forget_textures();
        g_mo.step = 0, g_mo.sel0 = g_mo.sel1 = 0;
    }
    igSameLine(0, 6 * sc);
    if (igSmallButton(TR("Abrir take..."))) {
        char path[1024] = "", err[256] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Take de mocap"), "tlmocap", path, sizeof path)) {
            forget_textures();
            if (!mw_load_take(W, path, err, sizeof err)) snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
        }
    }
    igEndDisabled();
    step_bar(app, sc, touch);
    job_line(app, sc);
    stale_banner(app, sc);
    igSeparator();
    igBeginChild_Str("##mocap_step", V2(0, 0), ImGuiChildFlags_None, 0);
    switch (g_mo.step) {
    case MW_STEP_SOURCES: step_sources(app, sc, touch); break;
    case MW_STEP_SYNC: step_sync(app, sc, touch); break;
    case MW_STEP_CALIB: step_calib(app, sc, touch); break;
    case MW_STEP_TRACK: step_track(app, sc, touch); break;
    case MW_STEP_CLEAN: step_clean(app, sc, touch); break;
    default: step_apply(app, sc, touch); break;
    }
    igEndChild();
    ui_area_end();
}

// Every redraw (the tab open or not): the job's results, the playhead, the phone's link from a QR code.
void ui_mocap_tick(App* app) {
    if (!g_mo.ready) {
#ifdef __ANDROID__
        ensure();
#else
        return;
#endif
    }
    MocapWizard* W = &g_mo.w;
    if (mw_poll(W)) {
        g_mo.msg[0] = 0;
        for (int i = 0; i < MW_MAX_SOURCES; i++) g_mo.frame_k[i] = -1; // the overlays changed
        g_mo.framed = false;
    }
    // the analysis of new sources starts by itself
    if (!mw_busy(W) && W->take.source_count && mw_needs_analysis(W) && W->state[MW_STEP_SOURCES] != MW_FAILED && !g_mo.recording)
        mw_start(W, MW_JOB_ANALYZE);
    if (g_mo.models_wait) { // the models came: the analysis again
        const MocapModelsJob* job = mocap_models_job();
        if (!tl_atomic_load((volatile int32_t*)&job->running)) {
            g_mo.models_wait = false;
            if (!job->error[0] && W->state[MW_STEP_SOURCES] == MW_FAILED) W->state[MW_STEP_SOURCES] = MW_TODO;
        }
    }
    if (g_mo.playing) {
        double t0, t1;
        span(&t0, &t1);
        W->time += igGetIO_Nil()->DeltaTime;
        if (W->time > t1) W->time = t0;
    }
#ifdef __ANDROID__
    double now = tl_time_seconds();
    if (now - g_mo.link_poll > 1.0) { // opened by the PC's QR code: this phone becomes its camera
        g_mo.link_poll = now;
        char link[256];
        if (tl_android_take_link(link, sizeof link)) {
            link_from_text(link);
            app_set_workspace(app, WS_MOCAP);
            g_mo.step = MW_STEP_SOURCES;
            g_mo.show_phone = true;
            client_connect(app);
        }
    }
#else
    (void)app;
#endif
}

// Files dropped on the window while the Mocap tab is shown: the videos go into the take.
bool ui_mocap_drop(App* app, int count, const char** paths) {
    if (app->workspace != WS_MOCAP) return false;
    ensure();
    int added = 0;
    for (int i = 0; i < count; i++) {
        if (!video_path_is_movie(paths[i])) continue;
        char err[256] = "";
        if (mw_add_video(&g_mo.w, paths[i], err, sizeof err) >= 0) added++;
        else snprintf(g_mo.msg, sizeof g_mo.msg, "%s", err);
    }
    if (added) g_mo.step = MW_STEP_SOURCES;
    return added > 0;
}

// Adds a video as if dropped (the smoke test and the tests of the tab)
int ui_mocap_add_video(const char* path, char* err, size_t cap) {
    ensure();
    return mw_add_video(&g_mo.w, path, err, cap);
}

// Opens a step as a click on it does (a step never run starts by itself)
void ui_mocap_open_step(int step) {
    ensure();
    if (step >= 0 && step < MW_STEP_COUNT) open_step(step);
}

// Aplicar with the defaults: the body on the first target (the new skeleton "Mocap Tlender"), the face on the first
// face target when there is one. The smoke test's click on the button.
bool ui_mocap_apply_default(App* app, char* err, size_t cap) {
    ensure();
    MocapWizard* W = &g_mo.w;
    MwxApplyOptions o;
    memset(&o, 0, sizeof o);
    o.body_target = mw_result(W)->frames > 1 ? 0 : -1;
    MwxTarget ft[8];
    o.face_target = W->face.frames > 0 && mwx_face_targets(&app->scene, ft, 8) > 0 ? 0 : -1;
    o.frame_start = app->scene.frame_start;
    o.fingers = true;
    o.polish_layer = o.reduce_keys = true;
    snprintf(o.layer_name, sizeof o.layer_name, "Mocap");
    if (!mw_apply(W, &app->scene, &o, err, cap)) return false;
    undo_push(app, N_("Aplicar o mocap"));
    app_evaluate(app);
    return true;
}

bool ui_mocap_apply_chosen(App* app, char* err, size_t cap) {
    ensure();
    MocapWizard* W = &g_mo.w;
    Scene* s = &app->scene;
    const MwMotion* m = mw_result(W);
    MwxApplyOptions o;
    memset(&o, 0, sizeof o);
    o.body_target = m->frames > 1 ? g_mo.body_target : -1;
    o.face_target = W->face.frames > 0 ? g_mo.face_target : -1;
    o.frame_start = s->frame_start;
    o.fingers = g_mo.fingers;
    o.polish_layer = !g_mo.no_polish;
    o.reduce_keys = !g_mo.all_keys;
    snprintf(o.layer_name, sizeof o.layer_name, "Mocap %s", W->take.name[0] ? W->take.name : "");
    if (!mw_apply(W, s, &o, err, cap)) return false;
    undo_push(app, N_("Aplicar o mocap"));
    app_evaluate(app);
    app_set_status(app, "%s", W->applied.message);
    return true;
}

bool ui_mocap_choose_character(App* app) {
    ensure();
    MwxTarget bt[64], ft[64];
    int nb = mwx_targets(&app->scene, bt, 64), nf = mwx_face_targets(&app->scene, ft, 64);
    int b = -1;
    for (int i = 0; i < nb && b < 0; i++)
        if (bt[i].kind == MWX_TARGET_CHARACTER) b = i;
    if (b < 0) return false;
    g_mo.body_target = b;
    g_mo.face_target = -1;
    for (int i = 0; i < nf && g_mo.face_target < 0; i++)
        if (ft[i].object == bt[b].object) g_mo.face_target = i;
    if (g_mo.face_target < 0 && nf > 0) g_mo.face_target = 0;
    return true;
}

// The tab's state in words (the smoke test's log)
void ui_mocap_describe(char* out, size_t cap) {
    ensure();
    MocapWizard* W = &g_mo.w;
    static const char* const st[] = { "todo", "running", "done", "failed", "stale" };
    int n = snprintf(out, cap, "fontes %d, passo %d;", W->take.source_count, g_mo.step + 1);
    for (int s = 0; s < MW_STEP_COUNT && n > 0 && (size_t)n < cap; s++)
        n += snprintf(out + n, cap - (size_t)n, " %s=%s", mw_step_label(s), st[W->state[s] < 5 ? W->state[s] : 0]);
}
