// B4: the window "Tomada de tracking (ARCore)". On the phone: ARCore's camera opened, the take's quality live (tracking,
// ARCore's points, frame rate, motion blur, speed, brightness), Gravar / Parar, the takes recorded and "Enviar ao PC"
// over the Wi-Fi (mocap_link_send_take). On the PC: "Receber tomadas do celular" (its own server, MOCAP_LINK_TAKE_PORT),
// the takes that arrived and "Abrir como clipe" (the lens, the rolling shutter and the poses as the solve's priors).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include "app.h"
#include "app_tracking.h"
#include "artake.h"
#include "artake_rec.h"
#include "i18n.h"
#include "mocap_link.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"
#include "vcam_arcore.h"

#ifdef __ANDROID__
#include <pthread.h>
#include <sys/system_properties.h>

#include "../android/tl_android.h"
#endif

#define ATK_MAX_TAKES 64

static struct {
    bool open;
    char msg[400];
    // the takes on this device (the phone's recordings or the PC's received ones)
    char takes[ATK_MAX_TAKES][128];
    int ntakes;
    double listed_at;
    // the phone
    ArTakeRec* rec;
    char host[128];
    int port;
    volatile int send_busy, send_progress, send_cancel;
    char send_msg[600];
    char send_take[128];
    // the PC
    MocapLinkServer* srv;
    char addresses[512];
    char media[1024];
    int limit_gb; // a take's limit on this PC (the whole take; one file of it: 3/4)
} g_at;

static void takes_dir(char* out, size_t cap) {
#ifdef __ANDROID__
    snprintf(out, cap, "%s/tomadas", tl_android_files_dir());
#else
    snprintf(out, cap, "%s/tomadas", g_at.media);
#endif
}

static void list_add(void* user, const char* name) {
    (void)user;
    if (g_at.ntakes >= ATK_MAX_TAKES || name[0] == '.' || strlen(name) >= 128) return;
    char d[1024], dir[1300];
    takes_dir(d, sizeof d);
    snprintf(dir, sizeof dir, "%s/%s", d, name);
    if (artake_is_dir(dir)) snprintf(g_at.takes[g_at.ntakes++], 128, "%s", name);
}

static int name_desc(const void* a, const void* b) { return -strcmp((const char*)a, (const char*)b); }

static void list_takes(void) {
    g_at.ntakes = 0;
    char d[1024];
    takes_dir(d, sizeof d);
    tl_list_subdirs(d, list_add, NULL); // the takes are folders (tl_list_dir gives files only)
    if (g_at.ntakes > 1) qsort(g_at.takes, (size_t)g_at.ntakes, 128, name_desc); // newest first (the names are dates)
    g_at.listed_at = tl_time_seconds();
}

void ui_artake_open(App* app) {
    (void)app;
    g_at.open = true;
    if (!g_at.port) g_at.port = MOCAP_LINK_TAKE_PORT;
    g_at.listed_at = 0;
}

#ifdef __ANDROID__
static void device_name(char* out, size_t cap) {
    char model[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.model", model);
    snprintf(out, cap, "%s", model[0] ? model : "Tlender Mobile");
}

static void* send_main(void* arg) {
    (void)arg;
    char d[1024], dir[1300], pk[1400], dev[96];
    takes_dir(d, sizeof d);
    snprintf(dir, sizeof dir, "%s/%s", d, g_at.send_take);
    snprintf(pk, sizeof pk, "%s/%s%s", tl_android_cache_dir(), g_at.send_take, ARTAKE_PACK_EXT);
    device_name(dev, sizeof dev);
    char err[256] = "";
    if (!artake_pack(dir, pk, err, sizeof err)) {
        snprintf(g_at.send_msg, sizeof g_at.send_msg, "%s", err);
    } else {
        if (mocap_link_send_take(g_at.host, g_at.port, pk, dev, &g_at.send_progress, &g_at.send_cancel, g_at.send_msg,
                                 sizeof g_at.send_msg)) {
            char mark[1400];
            snprintf(mark, sizeof mark, "%s/.enviada", dir); // the RealScan's mark: the PC confirmed it
            FILE* f = fopen(mark, "wb");
            if (f) fclose(f);
        }
        remove(pk);
    }
    g_at.send_busy = 0;
    return NULL;
}

static void start_send(const char* take) {
    if (g_at.send_busy || !g_at.host[0]) return;
    snprintf(g_at.send_take, sizeof g_at.send_take, "%s", take);
    g_at.send_msg[0] = 0;
    g_at.send_progress = 0;
    g_at.send_cancel = 0;
    g_at.send_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, send_main, NULL) != 0) g_at.send_busy = 0;
    else pthread_detach(th);
}

static void quality_line(const char* label, const char* value, int level) { // level 0 good, 1 so so, 2 bad
    static const ImVec4_c cols[3] = { { 0.45f, 0.9f, 0.5f, 1 }, { 1.0f, 0.75f, 0.3f, 1 }, { 1.0f, 0.4f, 0.35f, 1 } };
    igTextUnformatted(label, NULL);
    igSameLine(150 * igGetFontSize() / 14.0f, -1);
    igTextColored(cols[level < 0 ? 0 : level > 2 ? 2 : level], "%s", value);
}

static void phone_panel(App* app, float sc) {
    float bh = 44 * sc;
    if (!g_at.rec) {
        igTextWrapped("%s", TR("Grava a tomada de camera tracking com o ARCore: o vídeo, a pose e a lente de cada quadro, o IMU, a profundidade e "
                               "os planos. No PC ela abre como clipe e o Resolver usa as poses (escala em metros)."));
        if (igButton(TR("Abrir a câmera (ARCore)"), V2(0, bh))) {
            char d[1024], err[256] = "", dev[96];
            takes_dir(d, sizeof d);
            tl_make_dirs(d);
            device_name(dev, sizeof dev);
            g_at.rec = artake_rec_open(d, dev, err, sizeof err);
            if (!g_at.rec) snprintf(g_at.msg, sizeof g_at.msg, "%s", err);
            else g_at.msg[0] = 0;
        }
        return;
    }
    ArTakeRecStatus st;
    artake_rec_status(g_at.rec, &st);
    if (st.ar_state == VAR_NEEDS_INSTALL) {
        igTextWrapped("%s", st.ar_msg);
        if (igButton(TR("Instalar o ARCore (Play Store)"), V2(0, bh))) vcam_ar_install();
    } else if (!st.ready || st.ar_state == VAR_ERROR) {
        igTextWrapped("%s", st.ar_msg);
    } else {
        char v[160];
        snprintf(v, sizeof v, "%d x %d a %d fps%s", st.img_w, st.img_h, st.img_fps, st.depth ? TR(", com profundidade") : "");
        quality_line(TR("Câmera"), v, 0);
        quality_line(TR("Rastreio"), st.tracking ? TR("rastreando") : st.ar_msg, st.tracking ? 0 : 2);
        snprintf(v, sizeof v, "%d", st.features);
        quality_line(TR("Pontos do ARCore"), v, st.features >= 100 ? 0 : st.features >= 40 ? 1 : 2);
        snprintf(v, sizeof v, "%.1f", st.fps);
        quality_line(TR("Quadros por segundo"), v, st.fps >= st.img_fps * 0.9f ? 0 : st.fps >= st.img_fps * 0.6f ? 1 : 2);
        snprintf(v, sizeof v, "%.1f px", st.blur_px);
        quality_line(TR("Desfoque de movimento"), v, st.blur_px < 1.0f ? 0 : st.blur_px < 3.0f ? 1 : 2);
        snprintf(v, sizeof v, "%.0f °/s, %.2f m/s", st.ang_speed, st.lin_speed);
        quality_line(TR("Velocidade"), v, st.ang_speed < 60 ? 0 : st.ang_speed < 120 ? 1 : 2);
        snprintf(v, sizeof v, "%.0f", st.luma);
        quality_line(TR("Brilho"), v, st.luma >= 50 && st.luma <= 210 ? 0 : st.luma >= 25 ? 1 : 2);
        igSeparator();
        if (!st.recording) {
            if (igButton(TR("Gravar"), V2(-1, bh))) {
                // a portrait take turns the sensor's landscape image by 90 degrees (the back camera of the phones)
                ImVec2_c ds = igGetIO_Nil()->DisplaySize;
                int rot = ds.y > ds.x ? 90 : 0;
                char err[256] = "";
                if (!artake_rec_start(g_at.rec, rot, err, sizeof err)) snprintf(g_at.msg, sizeof g_at.msg, "%s", err);
                else g_at.msg[0] = 0;
            }
        } else {
            snprintf(v, sizeof v, TR("Gravando %.1f s: %d quadros (%d com a pose), %d descartados, %d mapas de profundidade, %d do IMU"),
                     st.seconds, st.frames, st.tracked_frames, st.dropped, st.depth_maps, st.imu_samples);
            igTextColored(V4(1.0f, 0.45f, 0.4f, 1.0f), "%s", v);
            if (igButton(TR("Parar"), V2(-1, bh))) {
                char dir[1024] = "";
                if (!artake_rec_stop(g_at.rec, dir, sizeof dir)) {
                    ArTakeRecStatus s2;
                    artake_rec_status(g_at.rec, &s2);
                    snprintf(g_at.msg, sizeof g_at.msg, "%s", s2.msg[0] ? s2.msg : TR("A tomada não foi gravada inteira."));
                } else {
                    snprintf(g_at.msg, sizeof g_at.msg, TR("Tomada gravada: %s"), dir);
                }
                g_at.listed_at = 0;
            }
        }
    }
    if (!st.recording && igButton(TR("Fechar a câmera"), V2(0, bh * 0.8f))) {
        artake_rec_close(g_at.rec);
        g_at.rec = NULL;
    }
}

static void send_panel(float sc) {
    float bh = 44 * sc;
    igSeparator();
    igTextUnformatted(TR("Enviar ao PC (no PC: Janela > Tomada de tracking (ARCore) > Receber tomadas do celular)"), NULL);
    igSetNextItemWidth(170 * sc);
    igInputText(TR("Endereço do PC"), g_at.host, sizeof g_at.host, 0, NULL, NULL);
    igSameLine(0, 6 * sc);
    if (igButton(TR("Procurar PCs na rede"), V2(0, bh * 0.8f))) {
        MocapLinkPeer peers[4];
        int n = mocap_link_discover(NULL, MOCAP_LINK_TAKE_PORT, peers, 4, 1.5);
        if (n > 0) snprintf(g_at.host, sizeof g_at.host, "%s", peers[0].address), g_at.port = peers[0].port;
        else snprintf(g_at.msg, sizeof g_at.msg, "%s", TR("Nenhum PC respondeu na rede."));
    }
    if (g_at.send_busy) {
        igText(TR("Enviando %s: %d%%"), g_at.send_take, g_at.send_progress);
        if (igButton(TR("Cancelar"), V2(0, bh * 0.8f))) g_at.send_cancel = 1;
    } else if (g_at.send_msg[0]) {
        igTextWrapped("%s", g_at.send_msg);
    }
}
#endif

#ifndef __ANDROID__
static void pc_panel(App* app, float sc) {
    if (!g_at.srv) {
        igTextWrapped("%s", TR("Recebe as tomadas gravadas no Tlender Mobile com o ARCore pelo Wi-Fi. Também abre uma tomada já copiada: "
                               "Clipe > Abrir clipe... e escolha o tomada.json ou o vídeo dela."));
        if (g_at.limit_gb <= 0) g_at.limit_gb = (int)(ARTAKE_MAX_TAKE_BYTES >> 30);
        igSetNextItemWidth(110 * sc);
        igInputInt(TR("Limite por tomada (GB)"), &g_at.limit_gb, 1, 4, 0);
        g_at.limit_gb = g_at.limit_gb < 1 ? 1 : g_at.limit_gb > 256 ? 256 : g_at.limit_gb;
        if (igButton(TR("Receber tomadas do celular"), V2(0, 0))) {
            char dir[1024] = "", err[256] = "";
            if (app->filepath[0]) {
                snprintf(dir, sizeof dir, "%s", app->filepath);
                char* s1 = strrchr(dir, '/');
                char* s2 = strrchr(dir, '\\');
                char* s = s1 > s2 ? s1 : s2;
                if (s) *s = 0;
                else dir[0] = 0;
            }
            if (!dir[0]) tl_config_dir(dir, sizeof dir);
            snprintf(g_at.media, sizeof g_at.media, "%s", dir);
            // only the local network, only takes, the limits (B4: falha da revisão em 25/11/2026)
            MocapServerOpts op = { 0 };
            op.local_only = op.takes_only = true;
            op.take_max_bytes = (uint64_t)g_at.limit_gb << 30;
            op.take_max_file = op.take_max_bytes / 4 * 3;
            g_at.srv = mocap_link_server_start_ex(MOCAP_LINK_TAKE_PORT, g_at.media, &op, err, sizeof err);
            if (!g_at.srv) snprintf(g_at.msg, sizeof g_at.msg, "%s", err);
            else mocap_link_local_addresses(g_at.addresses, sizeof g_at.addresses), g_at.listed_at = 0;
        }
        return;
    }
    igTextColored(V4(0.45f, 0.9f, 0.5f, 1.0f), TR("Recebendo tomadas na porta %d (até %d GB cada)."), MOCAP_LINK_TAKE_PORT,
                  g_at.limit_gb);
    igTextWrapped("%s", TR("Só aceita celulares da rede local (Wi-Fi). Fechar esta janela para de receber. Endereços deste PC:"));
    igTextUnformatted(g_at.addresses, NULL);
    for (int i = 0; i < mocap_link_phone_count(g_at.srv); i++) {
        MocapPhoneInfo info;
        if (!mocap_link_phone_info(g_at.srv, i, &info) || !info.take) continue;
        // who sent it: the name the phone says and the address it came from
        if (info.state == MOCAP_PHONE_SENDING)
            igText(TR("%s (%s): recebendo %.1f de %.1f MB"), info.name, info.address, info.file_bytes / 1048576.0,
                   info.file_total / 1048576.0);
        else if (info.status[0])
            igTextWrapped("%s (%s): %s", info.name, info.address, info.status);
        if (info.state == MOCAP_PHONE_DONE) g_at.listed_at = 0;
    }
    char last[64] = "";
    int refused = mocap_link_server_refused(g_at.srv, last, sizeof last);
    if (refused)
        igTextColored(V4(1.0f, 0.6f, 0.4f, 1.0f), TR("Recusadas %d conexões de fora da rede local (a última de %s)."), refused,
                      last);
    if (igButton(TR("Parar de receber"), V2(0, 0))) {
        mocap_link_server_stop(g_at.srv);
        g_at.srv = NULL;
    }
    (void)sc;
}
#endif

void ui_artake_draw(App* app) {
    if (!g_at.open) return;
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(480.0f * sc, 520.0f * sc), ImGuiCond_FirstUseEver);
    bool open = true;
    if (igBegin(TR("Tomada de tracking (ARCore)"), &open, ImGuiWindowFlags_NoCollapse)) {
#ifdef __ANDROID__
        phone_panel(app, sc);
#else
        pc_panel(app, sc);
#endif
        if (g_at.msg[0]) igTextColored(V4(1.0f, 0.6f, 0.4f, 1.0f), "%s", g_at.msg);
        // the takes here (the phone's: send; the PC's received: open)
#ifndef __ANDROID__
        bool show = g_at.media[0] != 0;
#else
        bool show = true;
#endif
        if (show) {
            if (tl_time_seconds() - g_at.listed_at > 3.0) list_takes();
            igSeparator();
            igText(TR("Tomadas (%d)"), g_at.ntakes);
            for (int i = 0; i < g_at.ntakes; i++) {
                igPushID_Int(i);
                igTextUnformatted(g_at.takes[i], NULL);
                igSameLine(0, 8 * sc);
#ifdef __ANDROID__
                igBeginDisabled(g_at.send_busy || !g_at.host[0]);
                if (igSmallButton(TR("Enviar ao PC"))) start_send(g_at.takes[i]);
                igEndDisabled();
#else
                if (igSmallButton(TR("Abrir como clipe"))) {
                    char d[1024], dir[1300];
                    takes_dir(d, sizeof d);
                    snprintf(dir, sizeof dir, "%s/%s", d, g_at.takes[i]);
                    app_clip_open_path(app, dir);
                }
#endif
                igPopID();
            }
#ifdef __ANDROID__
            send_panel(sc);
#endif
        }
    }
    igEnd();
    if (!open) {
        g_at.open = false; // the phone's camera goes on until closed in the window
#ifndef __ANDROID__
        if (g_at.srv) { // the PC stops listening with the window (B4: nothing open to the network unseen)
            mocap_link_server_stop(g_at.srv);
            g_at.srv = NULL;
        }
#endif
    }
}
