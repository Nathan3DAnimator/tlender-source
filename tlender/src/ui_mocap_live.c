// Mocap by video, MC6: the live body from one camera (Window > Mocap: corpo ao vivo (teste)). A camera of this device
// (the PC's webcam, the phone's camera) goes through the light networks (mocap_mono_run.h: RTMW-m and BlazePose full)
// on a thread of its own, the live solver (mocap_mono_live_*) gives the joints in a world with the floor, and the
// window shows the 2D skeleton over the image and the 3D skeleton turning on its floor, with the frame rate, the delay
// and the feet's contacts. The real tab is MC11; this window is the preview the plan asks for.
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
#include "i18n.h"
#include "image.h"
#include "mocap_cam.h"
#include "mocap_models.h"
#include "mocap_mono_run.h"
#include "platform.h"
#include "ui.h"
#include "viewtex.h"

#define MAX_DEVS 12

// One published result (the worker writes one of three, the window reads the latest)
typedef struct LiveOut {
    float joints[MBJ_COUNT * 3];
    float conf[MBJ_COUNT];
    uint8_t contact[2];
    float obs[MMP_COUNT * 3]; // 2D, pixels of the frame below
    uint8_t* rgba;            // the frame (top row first), w x h
    int w, h, cap_bytes;
    double fps, delay_ms, ms_frame;
    bool floor_ok, body;
    int serial;
} LiveOut;

static struct {
    bool open;
    MocapCamDevice devs[MAX_DEVS];
    int dev_count, dev_sel;
    bool listed;
    MocapCam* cam;
    TlThread* thread;
    volatile int32_t stop, running;
    bool with_3d;
    float height, fov_deg;
    char status[512];
    LiveOut out[3];
    volatile int32_t latest, reading; // indices into out (-1: none)
    int shown_serial;
    TlImage img;
    int img_rev;
    float yaw;
    char device[48];
} g_lv = { .with_3d = true, .height = 1.75f, .fov_deg = 65.0f, .latest = -1, .reading = -1 };

void ui_mocap_live_open(App* app) {
    (void)app;
    g_lv.open = true;
}

static int live_main(void* arg) {
    (void)arg;
    char err[512] = "";
    MocapMonoTracker tr;
    if (!mocap_mono_tracker_open(&tr, MOCAP_SET_LIVE, NN_DEVICE_AUTO, g_lv.with_3d, err, sizeof err)) {
        snprintf(g_lv.status, sizeof g_lv.status, "%s", err);
        tl_atomic_store(&g_lv.running, 0);
        return 0;
    }
    snprintf(g_lv.device, sizeof g_lv.device, "%s", mocap_nn_device(tr.nn));
    MocapMonoSettings set;
    mocap_mono_defaults(&set);
    set.height = g_lv.height;
    MocapMonoLive* live = NULL;
    int serial = 0, lw = 0, lh = 0, published = 0;
    uint8_t* rgba = NULL;
    double fps = 0, last = 0;
    float obs[MMP_COUNT * 3], prior[MMP_COUNT * 4];
    while (!tl_atomic_load(&g_lv.stop)) {
        int w = 0, h = 0;
        double ftime = 0;
        if (!mocap_cam_preview(g_lv.cam, 960, &rgba, &w, &h, &serial, &ftime)) {
            tl_sleep_seconds(0.003);
            continue;
        }
        double t0 = tl_time_seconds();
        if (!live || w != lw || h != lh) { // the lens from the field of view (a webcam's is about 60-78 degrees)
            mocap_mono_live_free(live);
            MocapMonoLens L = { 0 };
            L.width = w, L.height = h;
            L.fx = L.fy = (float)w * 0.5f / tanf(g_lv.fov_deg * 0.5f * 3.14159265f / 180.0f);
            L.cx = w * 0.5f - 0.5f, L.cy = h * 0.5f - 0.5f;
            live = mocap_mono_live_new(&set, &L);
            lw = w, lh = h;
        }
        MocapImage img = { rgba, w, h, w * 4, 4 };
        if (!mocap_mono_tracker_frame(&tr, &img, obs, prior, err, sizeof err)) {
            snprintf(g_lv.status, sizeof g_lv.status, "%s", err);
            break;
        }
        // publish into a buffer the window is not reading and is not the latest
        int slot = 0;
        int lat = tl_atomic_load(&g_lv.latest), rd = tl_atomic_load(&g_lv.reading);
        while (slot == lat || slot == rd) slot++;
        LiveOut* o = &g_lv.out[slot];
        o->body = live && mocap_mono_live_push(live, ftime, obs, tr.p3 ? prior : NULL, o->joints, o->conf, o->contact);
        float cam12[12];
        o->floor_ok = live && mocap_mono_live_camera(live, cam12);
        memcpy(o->obs, obs, sizeof obs);
        int bytes = w * h * 4;
        if (o->cap_bytes < bytes) {
            uint8_t* nb = realloc(o->rgba, (size_t)bytes);
            if (nb) o->rgba = nb, o->cap_bytes = bytes;
        }
        if (o->cap_bytes >= bytes) memcpy(o->rgba, rgba, (size_t)bytes), o->w = w, o->h = h;
        double now = tl_time_seconds();
        if (last > 0) fps = fps > 0 ? fps * 0.9 + 0.1 / fmax(now - last, 1e-3) : 1.0 / fmax(now - last, 1e-3);
        last = now;
        o->fps = fps, o->ms_frame = (now - t0) * 1000.0, o->delay_ms = (now - ftime) * 1000.0;
        o->serial = ++published;
        tl_atomic_store(&g_lv.latest, slot);
    }
    free(rgba);
    mocap_mono_live_free(live);
    mocap_mono_tracker_close(&tr);
    tl_atomic_store(&g_lv.running, 0);
    return 0;
}

static void live_stop(void) {
    if (g_lv.thread) {
        tl_atomic_store(&g_lv.stop, 1);
        tl_thread_join(g_lv.thread);
        g_lv.thread = NULL;
    }
    if (g_lv.cam) mocap_cam_close(g_lv.cam);
    g_lv.cam = NULL;
    tl_atomic_store(&g_lv.latest, -1);
}

static void live_start(void) {
    live_stop();
    if (g_lv.dev_sel < 0 || g_lv.dev_sel >= g_lv.dev_count) return;
    const MocapCamDevice* d = &g_lv.devs[g_lv.dev_sel];
    int m = mocap_cam_pick_mode(d, 1280, 720, 30.0);
    const MocapCamMode* md = m >= 0 && m < d->mode_count ? &d->modes[m] : NULL;
    char err[256] = "";
    g_lv.cam = mocap_cam_open(d->id, md ? md->width : 0, md ? md->height : 0, md ? md->fps : 0.0, err, sizeof err);
    if (!g_lv.cam) {
        snprintf(g_lv.status, sizeof g_lv.status, "%s", err);
        return;
    }
    g_lv.status[0] = 0;
    tl_atomic_store(&g_lv.stop, 0);
    tl_atomic_store(&g_lv.running, 1);
    g_lv.thread = tl_thread_start(live_main, NULL);
    if (!g_lv.thread) tl_atomic_store(&g_lv.running, 0);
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

static uint32_t side_color(int a, int b) {
    bool left = (a >= MBJ_L_SHOULDER && a <= MBJ_L_HAND_TIP) || (b >= MBJ_L_UPPER_LEG && b <= MBJ_L_TOE_TIP) ||
                (a >= MBJ_L_UPPER_LEG && a <= MBJ_L_TOE_TIP);
    bool right = (a >= MBJ_R_SHOULDER && a <= MBJ_R_HAND_TIP) || (a >= MBJ_R_UPPER_LEG && a <= MBJ_R_TOE_TIP) ||
                 (b >= MBJ_R_UPPER_LEG && b <= MBJ_R_TOE_TIP);
    return left ? 0xFF50C8FF : (right ? 0xFFFF9A40 : 0xFFE0E0E0); // ABGR: left orange-yellow, right blue
}

// The 3D skeleton on its floor, seen from a turning camera (orthographic, Z up)
static void draw_3d(const LiveOut* o, float size) {
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c p0 = igGetCursorScreenPos();
    igDummy(V2(size, size));
    ImDrawList_AddRectFilled(dl, p0, V2(p0.x + size, p0.y + size), 0xFF262626, 4.0f, 0);
    if (!o->body) return;
    float cx = o->joints[MBJ_HIPS * 3], cy = o->joints[MBJ_HIPS * 3 + 1];
    float c = cosf(g_lv.yaw), s = sinf(g_lv.yaw), sc = size / 2.6f, el = 0.35f;
    float ce = cosf(el), se = sinf(el);
#define PROJ(px_, py_, pz_, out)                                                                                             \
    do {                                                                                                               \
        float rx = c * ((px_) - cx) - s * ((py_) - cy), ry = s * ((px_) - cx) + c * ((py_) - cy);                              \
        float sy = (pz_) * ce - ry * se;                                                                                 \
        (out) = V2(p0.x + size * 0.5f + rx * sc, p0.y + size * 0.88f - sy * sc);                                       \
    } while (0)
    for (int i = -4; i <= 4; i++) { // the floor's grid (50 cm) under the body
        ImVec2_c a, b;
        PROJ(cx + i * 0.5f, cy - 2.0f, 0.0f, a);
        PROJ(cx + i * 0.5f, cy + 2.0f, 0.0f, b);
        ImDrawList_AddLine(dl, a, b, 0xFF3C3C3C, 1.0f);
        PROJ(cx - 2.0f, cy + i * 0.5f, 0.0f, a);
        PROJ(cx + 2.0f, cy + i * 0.5f, 0.0f, b);
        ImDrawList_AddLine(dl, a, b, 0xFF3C3C3C, 1.0f);
    }
    for (int i = 0; i < NBONES; i++) {
        int a = k_bones[i][0], b = k_bones[i][1];
        ImVec2_c pa, pb;
        PROJ(o->joints[a * 3], o->joints[a * 3 + 1], o->joints[a * 3 + 2], pa);
        PROJ(o->joints[b * 3], o->joints[b * 3 + 1], o->joints[b * 3 + 2], pb);
        uint32_t col = side_color(a, b);
        if (o->conf[b] < 0.3f) col = (col & 0x00FFFFFF) | 0x70000000;
        ImDrawList_AddLine(dl, pa, pb, col, 2.5f);
    }
    for (int sd = 0; sd < 2; sd++) { // a contact: a green dot under the foot
        if (!o->contact[sd]) continue;
        int f = sd == 0 ? MBJ_L_FOOT : MBJ_R_FOOT;
        ImVec2_c p;
        PROJ(o->joints[f * 3], o->joints[f * 3 + 1], 0.0f, p);
        ImDrawList_AddCircleFilled(dl, p, 5.0f, 0xFF40E040, 12);
    }
#undef PROJ
}

void ui_mocap_live_draw(App* app) {
    if (!g_lv.open) return;
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(820.0f * sc, 560.0f * sc), ImGuiCond_FirstUseEver);
    bool open = true;
    if (igBegin(TR("Mocap: corpo ao vivo (teste)"), &open, ImGuiWindowFlags_NoCollapse)) {
        igTextWrapped("%s", TR("O corpo com uma câmera, ao vivo: as redes leves acham os pontos, o esqueleto aparece em 3D "
                               "sobre o chão. A aba Mocap completa vem depois."));
        if (!mocap_models_ready(MOCAP_SET_LIVE))
            igTextColored(V4(1.0f, 0.8f, 0.4f, 1.0f), "%s", TR("Faltam modelos: baixe em Preferências > IA > Modelos do mocap por vídeo."));
        if (!g_lv.listed) {
            g_lv.dev_count = mocap_cam_list(g_lv.devs, MAX_DEVS, false);
            g_lv.listed = true;
        }
        bool running = tl_atomic_load(&g_lv.running) != 0;
        igBeginDisabled(running);
        igSetNextItemWidth(260.0f * sc);
        const char* cur = g_lv.dev_sel >= 0 && g_lv.dev_sel < g_lv.dev_count ? g_lv.devs[g_lv.dev_sel].name : TR("(nenhuma câmera)");
        if (igBeginCombo(TR("Câmera"), cur, 0)) {
            for (int i = 0; i < g_lv.dev_count; i++)
                if (igSelectable_Bool(g_lv.devs[i].name, i == g_lv.dev_sel, 0, V2(0, 0))) g_lv.dev_sel = i;
            igEndCombo();
        }
        igSameLine(0, -1);
        if (igSmallButton(TR("Atualizar"))) g_lv.listed = false;
        igSetNextItemWidth(120.0f * sc);
        igDragFloat(TR("Altura do ator (m)"), &g_lv.height, 0.01f, 1.0f, 2.3f, "%.2f", 0);
        igSameLine(0, -1);
        igSetNextItemWidth(120.0f * sc);
        igDragFloat(TR("Campo de visão (graus)"), &g_lv.fov_deg, 0.5f, 30.0f, 120.0f, "%.0f", 0);
        igCheckbox(TR("Profundidade pela rede 3D (BlazePose)"), &g_lv.with_3d);
        igEndDisabled();
        if (!running ? igButton(TR("Começar"), V2(120.0f * sc, 0)) : igButton(TR("Parar"), V2(120.0f * sc, 0))) {
            if (running) live_stop();
            else live_start();
        }
        if (!running && g_lv.thread) live_stop(); // the worker ended by itself (an error): close the camera
        if (g_lv.status[0]) igTextColored(V4(1.0f, 0.6f, 0.4f, 1.0f), "%s", g_lv.status);
        // the latest result
        int li = tl_atomic_load(&g_lv.latest);
        if (li >= 0) {
            tl_atomic_store(&g_lv.reading, li);
            static LiveOut o; // a copy (the frame's pixels are taken from the slot while it is marked as read)
            const LiveOut* src = &g_lv.out[li];
            memcpy(o.joints, src->joints, sizeof o.joints), memcpy(o.conf, src->conf, sizeof o.conf);
            memcpy(o.contact, src->contact, sizeof o.contact), memcpy(o.obs, src->obs, sizeof o.obs);
            o.w = src->w, o.h = src->h, o.fps = src->fps, o.delay_ms = src->delay_ms, o.ms_frame = src->ms_frame;
            o.floor_ok = src->floor_ok, o.body = src->body;
            if (src->serial != g_lv.shown_serial && src->rgba && src->w > 0) {
                size_t n = (size_t)src->w * src->h;
                if (g_lv.img.width != src->w || g_lv.img.height != src->h || !g_lv.img.texels) {
                    free(g_lv.img.texels);
                    g_lv.img.texels = malloc(n * 4);
                    g_lv.img.width = src->w, g_lv.img.height = src->h;
                }
                if (g_lv.img.texels) {
                    for (int y = 0; y < src->h; y++)
                        memcpy(g_lv.img.texels + (size_t)(src->h - 1 - y) * src->w, src->rgba + (size_t)y * src->w * 4, (size_t)src->w * 4);
                    snprintf(g_lv.img.path, sizeof g_lv.img.path, "mocap://live");
                    g_lv.img.revision = ++g_lv.img_rev;
                }
                g_lv.shown_serial = src->serial;
            }
            tl_atomic_store(&g_lv.reading, -1);
            igText(TR("%.0f qps, %.1f ms por quadro, atraso %.0f ms, %s; chão %s; contatos: esq. %s, dir. %s"), o.fps,
                   o.ms_frame, o.delay_ms, g_lv.device, o.floor_ok ? TR("achado") : TR("provisório"),
                   o.contact[0] ? TR("sim") : TR("não"), o.contact[1] ? TR("sim") : TR("não"));
            float avail = igGetContentRegionAvail().x;
            float iw = avail * 0.58f, side = avail - iw - 8.0f * sc;
            int tw = 0, th = 0;
            VkDescriptorSet set = g_lv.img.texels ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &g_lv.img, &tw, &th) : NULL;
            ImVec2_c p = igGetCursorScreenPos();
            float ih = tw > 0 ? iw * th / tw : iw * 0.5625f;
            if (set && tw > 0) {
                ImTextureRef_c ref;
                ref._TexData = NULL;
                ref._TexID = (ImTextureID)(uintptr_t)set;
                ImDrawList_AddImage(igGetWindowDrawList(), ref, p, V2(p.x + iw, p.y + ih), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
                // the 2D skeleton over it
                float k = o.w > 0 ? iw / (float)o.w : 1.0f;
                for (int i = 0; i < NBONES; i++) {
                    int a = k_bones[i][0], b = k_bones[i][1];
                    if (o.obs[a * 3 + 2] <= 0 || o.obs[b * 3 + 2] <= 0) continue;
                    ImDrawList_AddLine(igGetWindowDrawList(), V2(p.x + (o.obs[a * 3] + 0.5f) * k, p.y + (o.obs[a * 3 + 1] + 0.5f) * k),
                                       V2(p.x + (o.obs[b * 3] + 0.5f) * k, p.y + (o.obs[b * 3 + 1] + 0.5f) * k), side_color(a, b), 2.0f);
                }
            }
            igDummy(V2(iw, ih));
            igSameLine(0, 8.0f * sc);
            g_lv.yaw += igGetIO_Nil()->DeltaTime * 0.4f;
            draw_3d(&o, fminf(side, ih > 0 ? fmaxf(ih, 200.0f * sc) : side));
        } else if (running) {
            igTextDisabled("%s", TR("Carregando as redes e esperando a câmera..."));
        }
    }
    igEnd();
    if (!open) {
        live_stop();
        free(g_lv.img.texels);
        memset(&g_lv.img, 0, sizeof g_lv.img);
        g_lv.open = false;
    }
}
