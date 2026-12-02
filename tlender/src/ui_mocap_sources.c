// Mocap by video, MC1: the minimum interface to try the sources (Window > Mocap: fontes (teste)). The real tab is MC11;
// this window only opens the cameras, records them with the phones, and keeps the take (mocap_take.h): the webcams
// of this device with their modes, the phones that connect to this PC, this device as a camera of another PC (Tlender
// Mobile), video files added to the take, and the .tlmocap saved and listed in the scene.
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
#include "mocap_link.h"
#include "mocap_take.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"
#include "viewtex.h"

#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#define MAX_DEVS 12
#define MAX_OPEN 4

typedef struct View {
    TlImage img;      // the texture (bottom row first)
    uint8_t* rgba;    // the latest frame (top row first)
    int w, h, serial;
    double shown_at;
} View;

static struct {
    bool open;
    MocapTake take;
    bool take_ready;
    char status[256];
    // this device's cameras
    MocapCamDevice devs[MAX_DEVS];
    int dev_count;
    bool listed;
    int dev_sel, mode_sel;
    MocapCam* cams[MAX_OPEN];
    View cam_view[MAX_OPEN];
    bool recording;
    double origin;
    // phones that connect to this PC
    MocapLinkServer* server;
    char addresses[256];
    View phone_view[MOCAP_LINK_MAX_PHONES];
    // this device as a camera of a PC
    MocapLinkClient* client;
    char host[64];
    int port;
    View client_view;
    MocapLinkPeer peers[8];
    int peer_count;
    int view_rev;
} g_mc;

void ui_mocap_sources_open(App* app) {
    (void)app;
    g_mc.open = true;
    if (!g_mc.take_ready) {
        mocap_take_init(&g_mc.take);
        g_mc.take_ready = true;
        g_mc.port = MOCAP_LINK_PORT;
    }
}

// The take's file when it has none yet: next to the scene's file (or in the settings folder), mocap/Take_<time>
static void default_take_path(App* app, char* out, size_t cap) {
    char dir[1024] = "";
    if (app->filepath[0]) mocap_path_dir(app->filepath, dir, sizeof dir);
    else tl_config_dir(dir, sizeof dir);
    snprintf(out, cap, "%s%smocap/Take_%lld%s", dir, dir[0] ? "/" : "", (long long)tl_unix_time(), MOCAP_TAKE_EXT);
}

static void media_dir(App* app, char* out, size_t cap) {
    if (!g_mc.take.path[0]) default_take_path(app, g_mc.take.path, sizeof g_mc.take.path);
    mocap_take_media_dir(g_mc.take.path, out, cap);
}

// The frame into the view's texture, a few times a second at most
static void view_update(View* v, int slot, double now) {
    if (!v->rgba || v->w <= 0 || v->h <= 0 || now - v->shown_at < 0.15) return;
    size_t n = (size_t)v->w * v->h;
    if (v->img.width != v->w || v->img.height != v->h || !v->img.texels) {
        free(v->img.texels);
        v->img.texels = malloc(n * 4);
        v->img.width = v->w;
        v->img.height = v->h;
    }
    if (!v->img.texels) return;
    for (int y = 0; y < v->h; y++)
        memcpy(v->img.texels + (size_t)(v->h - 1 - y) * v->w, v->rgba + (size_t)y * v->w * 4, (size_t)v->w * 4);
    snprintf(v->img.path, sizeof v->img.path, "mocap://preview/%d", slot);
    v->img.revision = ++g_mc.view_rev;
    v->shown_at = now;
}

static void view_draw(App* app, View* v, float width) {
    if (!v->img.texels) {
        igTextDisabled("%s", TR("(sem imagem ainda)"));
        return;
    }
    int tw = 0, th = 0;
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &v->img, &tw, &th);
    if (!set || tw <= 0 || th <= 0) return;
    float h = width * th / tw;
    ImVec2_c p = igGetCursorScreenPos();
    igDummy(V2(width, h));
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    ImDrawList_AddImage(igGetWindowDrawList(), ref, p, V2(p.x + width, p.y + h), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
}

static void view_free(View* v) {
    free(v->rgba);
    free(v->img.texels);
    memset(v, 0, sizeof *v);
}

static void add_video(App* app) {
    char paths[8][1024];
    int n = platform_file_dialog_multi(app->window, TR("Vídeos"), "mp4;mov;avi;mkv;webm;m4v;mts;m2ts", paths, 8);
    for (int i = 0; i < n; i++) {
        MocapSource s;
        mocap_source_init(&s);
        char err[256];
        if (mocap_source_from_video(&s, paths[i], err, sizeof err)) {
            if (mocap_take_add_source(&g_mc.take, &s) < 0) snprintf(g_mc.status, sizeof g_mc.status, "%s", TR("O take está cheio."));
        } else {
            snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
        }
        mocap_source_free(&s);
    }
    mocap_take_update_duration(&g_mc.take);
}

static void save_take(App* app, bool ask) {
    char path[1024];
    snprintf(path, sizeof path, "%s", g_mc.take.path);
    if (!path[0]) default_take_path(app, path, sizeof path);
    if (ask && !platform_file_dialog_ext(app->window, true, TR("Take de mocap"), "tlmocap", path, sizeof path)) return;
    char dir[1024], err[256];
    mocap_path_dir(path, dir, sizeof dir);
    if (dir[0]) tl_make_dirs(dir);
    mocap_take_update_duration(&g_mc.take);
    if (!mocap_take_save(&g_mc.take, path, err, sizeof err)) {
        snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
        return;
    }
    if (mocap_refs_add(&app->scene.mocap_takes, g_mc.take.name, path) >= 0) undo_push(app, N_("Take de mocap na cena"));
    snprintf(g_mc.status, sizeof g_mc.status, TR("Take salvo: %s"), path);
}

static void open_take(App* app, const char* given) {
    char path[1024];
    snprintf(path, sizeof path, "%s", given ? given : "");
    if (!given && !platform_file_dialog_ext(app->window, false, TR("Take de mocap"), "tlmocap", path, sizeof path)) return;
    char err[256];
    MocapTake k;
    mocap_take_init(&k);
    if (mocap_take_load(&k, path, err, sizeof err)) {
        mocap_take_free(&g_mc.take);
        g_mc.take = k;
        snprintf(g_mc.status, sizeof g_mc.status, TR("Take aberto: %s"), path);
    } else {
        mocap_take_free(&k);
        snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
    }
}

static int local_kind(void) {
#ifdef __ANDROID__
    return MOCAP_SRC_PHONE; // the phone's own camera
#else
    return MOCAP_SRC_WEBCAM;
#endif
}

static void record(App* app, bool on) {
    if (on == g_mc.recording) return;
    char dir[1024], err[256];
    media_dir(app, dir, sizeof dir);
    if (on) {
        g_mc.origin = tl_time_seconds();
        g_mc.take.clock_origin = g_mc.origin;
        int started = 0;
        for (int i = 0; i < MAX_OPEN; i++) {
            if (!g_mc.cams[i]) continue;
            char path[1100];
            snprintf(path, sizeof path, "%s/cam%d_%lld", dir, i + 1, (long long)tl_unix_time());
            if (mocap_cam_record_start(g_mc.cams[i], path, err, sizeof err)) started++;
            else snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
        }
        if (g_mc.server) started += mocap_link_record_start(g_mc.server, 0, 0, 0.0);
        g_mc.recording = started > 0;
        if (!started && !g_mc.status[0]) snprintf(g_mc.status, sizeof g_mc.status, "%s", TR("Nenhuma câmera aberta."));
        return;
    }
    for (int i = 0; i < MAX_OPEN; i++) {
        if (!g_mc.cams[i] || !mocap_cam_recording(g_mc.cams[i])) continue;
        MocapSource s;
        mocap_source_init(&s);
        double first = 0.0;
        if (mocap_cam_record_stop(g_mc.cams[i], &s, &first, err, sizeof err)) {
            s.kind = local_kind();
            snprintf(s.device, sizeof s.device, "%s", g_mc.devs[0].id[0] ? mocap_cam_name(g_mc.cams[i]) : "");
            s.sync_method = MOCAP_SYNC_CLOCK; // this device's own clock: exact
            s.sync_offset = first - g_mc.origin;
            s.sync_confidence = 1.0f;
            mocap_take_add_source(&g_mc.take, &s);
        } else {
            snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
        }
        mocap_source_free(&s);
    }
    if (g_mc.server) mocap_link_record_stop(g_mc.server);
    mocap_take_update_duration(&g_mc.take);
    g_mc.recording = false;
}

static void device_name(char* out, size_t cap) {
#ifdef __ANDROID__
    char model[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.model", model);
    snprintf(out, cap, "%s", model[0] ? model : "Tlender Mobile");
#else
    char host[64] = "";
    const char* h = getenv("COMPUTERNAME");
    snprintf(host, sizeof host, "%s", h ? h : "PC");
    snprintf(out, cap, "%s", host);
#endif
}

static void draw_take(App* app, float sc) {
    MocapTake* k = &g_mc.take;
    igSetNextItemWidth(200.0f * sc);
    igInputText(TR("Nome"), k->name, sizeof k->name, 0, NULL, NULL);
    if (igButton(TR("Novo"), V2(0, 0)) && !g_mc.recording) {
        mocap_take_free(k);
        mocap_take_init(k);
    }
    igSameLine(0, -1);
    if (igButton(TR("Abrir..."), V2(0, 0)) && !g_mc.recording) open_take(app, NULL);
    igSameLine(0, -1);
    if (igButton(TR("Salvar"), V2(0, 0))) save_take(app, false);
    igSameLine(0, -1);
    if (igButton(TR("Salvar como..."), V2(0, 0))) save_take(app, true);
    igSameLine(0, -1);
    if (igButton(TR("Adicionar vídeo..."), V2(0, 0))) add_video(app);
    if (k->path[0]) igTextDisabled("%s", k->path);
    MocapTakeRefs* refs = app->scene.mocap_takes;
    if (refs && refs->count) {
        igSetNextItemWidth(260.0f * sc);
        if (igBeginCombo(TR("Takes da cena"), refs->items[refs->active].name, 0)) {
            for (int i = 0; i < refs->count; i++)
                if (igSelectable_Bool(refs->items[i].name, i == refs->active, 0, V2(0, 0))) {
                    refs->active = i;
                    open_take(app, refs->items[i].path);
                }
            igEndCombo();
        }
    }
    igText(TR("%d fonte(s), %.2f s"), k->source_count, k->duration);
    int remove = -1;
    for (int i = 0; i < k->source_count; i++) {
        MocapSource* s = &k->sources[i];
        igPushID_Int(i);
        igSeparator();
        igText("%s  [%s]", s->name, TR(mocap_source_kind_label(s->kind)));
        igSameLine(0, -1);
        if (igSmallButton(TR("Remover"))) remove = i;
        igSetNextItemWidth(120.0f * sc);
        if (igBeginCombo(TR("Uso"), TR(mocap_role_label(s->role)), 0)) {
            for (int r = 0; r < MOCAP_ROLE_COUNT; r++)
                if (igSelectable_Bool(TR(mocap_role_label(r)), r == s->role, 0, V2(0, 0))) s->role = r;
            igEndCombo();
        }
        igText(TR("%d x %d, %.2f qps nominal, %.2f medido, %d quadros%s"), s->width, s->height, s->fps_nominal,
               mocap_source_measured_fps(s), s->frame_count, mocap_source_variable_rate(s) ? TR(" (fps variável)") : "");
        igText(TR("Sincronia: %s, início em %.3f s (escala %.6f, confiança %.2f, erro do relógio %.1f ms)"),
               TR(mocap_sync_method_label(s->sync_method)), s->sync_offset, s->sync_scale, s->sync_confidence,
               s->clock_error * 1000.0);
        igTextDisabled("%s", s->path);
        igPopID();
    }
    if (remove >= 0) {
        mocap_take_remove_source(k, remove);
        mocap_take_update_duration(k);
    }
}

// The mode a camera starts in: 1080p at 30 when it has it (else the closest), never a slideshow
static int default_mode(const MocapCamDevice* d) {
    int m = mocap_cam_pick_mode(d, 1920, 1080, 30.0);
    return m < 0 ? 0 : m;
}

static void draw_cameras(App* app, float sc, double now) {
    if (igButton(TR("Procurar câmeras"), V2(0, 0)) || !g_mc.listed) {
        g_mc.dev_count = mocap_cam_list(g_mc.devs, MAX_DEVS, false);
        g_mc.listed = true;
        if (g_mc.dev_sel >= g_mc.dev_count) g_mc.dev_sel = 0;
        g_mc.mode_sel = g_mc.dev_count ? default_mode(&g_mc.devs[g_mc.dev_sel]) : 0;
    }
    if (!mocap_cam_available()) igTextDisabled("%s", TR("Câmeras indisponíveis nesta plataforma."));
    else if (!g_mc.dev_count) igTextDisabled("%s", TR("Nenhuma câmera encontrada."));
    for (int i = 0; i < g_mc.dev_count; i++) { // the list (the "pronto" of MC1: the real webcam listed in the app)
        const MocapCamDevice* d = &g_mc.devs[i];
        igPushID_Int(i);
        if (igRadioButton_Bool(d->name, g_mc.dev_sel == i)) {
            g_mc.dev_sel = i;
            g_mc.mode_sel = default_mode(d);
        }
        igSameLine(0, -1);
        igTextDisabled(TR("%d modos"), d->mode_count);
        igPopID();
    }
    if (g_mc.dev_count > 0) {
        const MocapCamDevice* d = &g_mc.devs[g_mc.dev_sel];
        char label[64] = "";
        if (g_mc.mode_sel < d->mode_count) {
            const MocapCamMode* m = &d->modes[g_mc.mode_sel];
            snprintf(label, sizeof label, "%d x %d @ %.0f %s", m->width, m->height, m->fps, m->format);
        }
        igSetNextItemWidth(220.0f * sc);
        if (igBeginCombo(TR("Modo"), label, 0)) {
            for (int m = 0; m < d->mode_count; m++) {
                char t[64];
                snprintf(t, sizeof t, "%d x %d @ %.0f %s", d->modes[m].width, d->modes[m].height, d->modes[m].fps, d->modes[m].format);
                igPushID_Int(m);
                if (igSelectable_Bool(t, m == g_mc.mode_sel, 0, V2(0, 0))) g_mc.mode_sel = m;
                igPopID();
            }
            igEndCombo();
        }
        igSameLine(0, -1);
        if (igButton(TR("Abrir câmera"), V2(0, 0))) {
            int slot = -1;
            for (int i = 0; i < MAX_OPEN && slot < 0; i++)
                if (!g_mc.cams[i]) slot = i;
            const MocapCamMode* m = g_mc.mode_sel < d->mode_count ? &d->modes[g_mc.mode_sel] : NULL;
            char err[256] = "";
            if (slot < 0) snprintf(g_mc.status, sizeof g_mc.status, "%s", TR("Câmeras demais abertas."));
            else if (!(g_mc.cams[slot] = mocap_cam_open(d->id, m ? m->width : 0, m ? m->height : 0, m ? m->fps : 0.0, err, sizeof err)))
                snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
        }
    }
    float pw = 220.0f * sc;
    for (int i = 0; i < MAX_OPEN; i++) {
        MocapCam* c = g_mc.cams[i];
        if (!c) continue;
        View* v = &g_mc.cam_view[i];
        if (mocap_cam_preview(c, 480, &v->rgba, &v->w, &v->h, &v->serial, NULL)) view_update(v, i, now);
        igPushID_Int(100 + i);
        int w, h;
        double fps;
        mocap_cam_mode(c, &w, &h, &fps);
        igText(TR("%s: %d x %d, %.1f qps (chegando %.1f)%s"), mocap_cam_name(c), w, h, fps, mocap_cam_rate(c),
               mocap_cam_recording(c) ? TR(" - gravando") : "");
        igSameLine(0, -1);
        if (igSmallButton(TR("Fechar")) && !mocap_cam_recording(c)) {
            mocap_cam_close(c);
            g_mc.cams[i] = NULL;
            view_free(v);
            igPopID();
            continue;
        }
        view_draw(app, v, pw);
        igPopID();
    }
}

static void draw_server(App* app, float sc, double now) {
    (void)sc;
    bool on = g_mc.server != NULL;
    if (igCheckbox(TR("Receber celulares (Tlender Mobile como câmera)"), &on)) {
        if (on && !g_mc.server) {
            char dir[1024], err[256];
            media_dir(app, dir, sizeof dir);
            g_mc.server = mocap_link_server_start(MOCAP_LINK_PORT, dir, err, sizeof err);
            if (!g_mc.server) snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
            mocap_link_local_addresses(g_mc.addresses, sizeof g_mc.addresses);
        } else if (!on && g_mc.server && !g_mc.recording) {
            mocap_link_server_stop(g_mc.server);
            g_mc.server = NULL;
            for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) view_free(&g_mc.phone_view[i]);
        }
    }
    if (!g_mc.server) return;
    igTextWrapped(TR("No celular: Janela > Mocap: fontes (teste) > Ser câmera de um PC, endereço %s, porta %d (mesma rede Wi-Fi)."),
                  g_mc.addresses[0] ? g_mc.addresses : "?", mocap_link_server_port(g_mc.server));
    char dir[1024];
    media_dir(app, dir, sizeof dir);
    mocap_link_server_set_media_dir(g_mc.server, dir);
    int n = mocap_link_phone_count(g_mc.server);
    static const char* const STATES[] = { N_("conectado, acertando o relógio"), N_("pronto"), N_("gravando"),
                                          N_("enviando o vídeo"), N_("vídeo recebido"), N_("erro"), N_("desconectado") };
    for (int i = 0; i < n; i++) {
        MocapPhoneInfo info;
        if (!mocap_link_phone_info(g_mc.server, i, &info)) continue;
        View* v = &g_mc.phone_view[i];
        if (mocap_link_phone_preview(g_mc.server, i, &v->rgba, &v->w, &v->h, &v->serial)) view_update(v, 10 + i, now);
        igPushID_Int(200 + i);
        igSeparator();
        igText("%s (%s) - %s", info.name, info.address, TR(STATES[info.state >= 0 && info.state <= 6 ? info.state : 5]));
        igText(TR("%s: %d x %d @ %.0f; relógio %+.1f ms ± %.1f ms (%d trocas, deriva %.1f ppm); prévia %.1f/s"), info.camera,
               info.width, info.height, info.fps, info.clock_offset * 1000.0, info.clock_error * 1000.0, info.clock_samples,
               info.clock_drift * 1e6, info.preview_rate);
        if (info.state == MOCAP_PHONE_RECORDING) igText(TR("%d quadros gravados"), info.frames_recorded);
        if (info.state == MOCAP_PHONE_SENDING && info.file_total > 0)
            igProgressBar((float)((double)info.file_bytes / (double)info.file_total), V2(220.0f * sc, 0), NULL);
        if (info.status[0]) igTextDisabled("%s", info.status);
        view_draw(app, v, 220.0f * sc);
        igPopID();
    }
    if (mocap_link_collect(g_mc.server, &g_mc.take, g_mc.take.clock_origin) > 0)
        snprintf(g_mc.status, sizeof g_mc.status, "%s", TR("Vídeo do celular no take."));
}

static void draw_client(App* app, float sc, double now) {
    igSetNextItemWidth(160.0f * sc);
    igInputText(TR("Endereço do PC"), g_mc.host, sizeof g_mc.host, 0, NULL, NULL);
    igSameLine(0, -1);
    igSetNextItemWidth(90.0f * sc);
    igInputInt(TR("Porta"), &g_mc.port, 0, 0, 0);
    if (igButton(TR("Procurar PCs na rede"), V2(0, 0))) {
        g_mc.peer_count = mocap_link_discover(NULL, MOCAP_LINK_PORT, g_mc.peers, 8, 1.5);
        if (g_mc.peer_count > 0) {
            snprintf(g_mc.host, sizeof g_mc.host, "%s", g_mc.peers[0].address);
            g_mc.port = g_mc.peers[0].port;
        } else {
            snprintf(g_mc.status, sizeof g_mc.status, "%s", TR("Nenhum PC respondeu na rede."));
        }
    }
    for (int i = 0; i < g_mc.peer_count; i++) {
        igPushID_Int(300 + i);
        char t[160];
        snprintf(t, sizeof t, "%s (%s:%d)", g_mc.peers[i].name, g_mc.peers[i].address, g_mc.peers[i].port);
        if (igSelectable_Bool(t, strcmp(g_mc.host, g_mc.peers[i].address) == 0, 0, V2(0, 0))) {
            snprintf(g_mc.host, sizeof g_mc.host, "%s", g_mc.peers[i].address);
            g_mc.port = g_mc.peers[i].port;
        }
        igPopID();
    }
    if (!g_mc.client) {
        bool can = g_mc.host[0] && g_mc.dev_count > 0;
        igBeginDisabled(!can);
        if (igButton(TR("Ser câmera deste PC"), V2(0, 0))) {
            char err[256], dev[64], dir[1024];
            device_name(dev, sizeof dev);
            media_dir(app, dir, sizeof dir);
            const MocapCamDevice* d = &g_mc.devs[g_mc.dev_sel];
            // the camera can only be open once: the link takes it
            for (int i = 0; i < MAX_OPEN; i++)
                if (g_mc.cams[i] && !mocap_cam_recording(g_mc.cams[i])) {
                    mocap_cam_close(g_mc.cams[i]);
                    g_mc.cams[i] = NULL;
                    view_free(&g_mc.cam_view[i]);
                }
            const MocapCamMode* m = g_mc.mode_sel < d->mode_count ? &d->modes[g_mc.mode_sel] : NULL;
            g_mc.client = mocap_link_client_start(g_mc.host, g_mc.port, d->id, m ? m->width : 0, m ? m->height : 0,
                                                  m ? m->fps : 0.0, dir, dev, err, sizeof err);
            if (!g_mc.client) snprintf(g_mc.status, sizeof g_mc.status, "%s", err);
        }
        igEndDisabled();
        if (!g_mc.dev_count) igTextDisabled("%s", TR("Escolha uma câmera acima."));
        return;
    }
    char st[160];
    int state = mocap_link_client_state(g_mc.client, st, sizeof st);
    igText("%s", st);
    View* v = &g_mc.client_view;
    if (mocap_link_client_preview(g_mc.client, 480, &v->rgba, &v->w, &v->h, &v->serial)) view_update(v, 30, now);
    view_draw(app, v, 220.0f * sc);
    if (igButton(TR("Desconectar"), V2(0, 0)) || state == MOCAP_CLIENT_CLOSED) {
        mocap_link_client_stop(g_mc.client);
        g_mc.client = NULL;
        view_free(v);
        if (state == MOCAP_CLIENT_CLOSED) snprintf(g_mc.status, sizeof g_mc.status, "%s", st);
    }
}

void ui_mocap_sources_draw(App* app) {
    if (!g_mc.open) return;
    float sc = app->ui_scale;
    double now = tl_time_seconds();
    igSetNextWindowSize(V2(560.0f * sc, 640.0f * sc), ImGuiCond_FirstUseEver);
    bool open = true;
    if (igBegin(TR("Mocap: fontes (teste)"), &open, ImGuiWindowFlags_NoCollapse)) {
        igTextWrapped("%s", TR("Teste das fontes do mocap por vídeo: webcams, celulares e vídeos num take sincronizado pelo "
                               "relógio. A aba Mocap completa vem depois."));
        if (g_mc.status[0]) igTextColored(V4(1.0f, 0.8f, 0.4f, 1.0f), "%s", g_mc.status);
        bool any = g_mc.server != NULL;
        for (int i = 0; i < MAX_OPEN; i++) any = any || g_mc.cams[i];
        igBeginDisabled(!any);
        if (!g_mc.recording ? igButton(TR("Gravar"), V2(120.0f * sc, 0)) : igButton(TR("Parar"), V2(120.0f * sc, 0)))
            record(app, !g_mc.recording);
        igEndDisabled();
        if (g_mc.recording) {
            igSameLine(0, -1);
            igText(TR("Gravando: %.1f s"), now - g_mc.origin);
        }
        if (igCollapsingHeader_TreeNodeFlags(TR("Take"), ImGuiTreeNodeFlags_DefaultOpen)) draw_take(app, sc);
        if (igCollapsingHeader_TreeNodeFlags(TR("Câmeras deste aparelho"), ImGuiTreeNodeFlags_DefaultOpen)) draw_cameras(app, sc, now);
        if (igCollapsingHeader_TreeNodeFlags(TR("Celulares que filmam para este PC"), 0)) draw_server(app, sc, now);
        else if (g_mc.server) mocap_link_collect(g_mc.server, &g_mc.take, g_mc.take.clock_origin);
        if (igCollapsingHeader_TreeNodeFlags(TR("Ser câmera de um PC"), 0)) draw_client(app, sc, now);
    }
    igEnd();
    if (!open && !g_mc.recording) {
        g_mc.open = false;
        for (int i = 0; i < MAX_OPEN; i++) {
            if (g_mc.cams[i]) mocap_cam_close(g_mc.cams[i]);
            g_mc.cams[i] = NULL;
            view_free(&g_mc.cam_view[i]);
        }
        if (g_mc.client) mocap_link_client_stop(g_mc.client);
        g_mc.client = NULL;
        view_free(&g_mc.client_view);
        if (g_mc.server && !mocap_link_busy(g_mc.server)) {
            mocap_link_server_stop(g_mc.server);
            g_mc.server = NULL;
            for (int i = 0; i < MOCAP_LINK_MAX_PHONES; i++) view_free(&g_mc.phone_view[i]);
        }
    }
}

// The cameras listed on this device (the smoke test and the MC1 check: the real webcam appears in the app)
int ui_mocap_sources_listed(char* names, size_t cap) {
    if (!g_mc.listed) {
        g_mc.dev_count = mocap_cam_list(g_mc.devs, MAX_DEVS, false);
        g_mc.listed = true;
    }
    if (cap) names[0] = 0;
    for (int i = 0; i < g_mc.dev_count; i++) {
        size_t n = strlen(names);
        snprintf(names + n, cap - n, "%s%s (%d)", i ? "; " : "", g_mc.devs[i].name, g_mc.devs[i].mode_count);
    }
    return g_mc.dev_count;
}
