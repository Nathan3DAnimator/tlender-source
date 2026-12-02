// The Mocap tab's progress bar and video turning (ui_mocap_progress.h), PC.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "crashlog.h"
#include "i18n.h"
#include "image.h"
#include "mocap_preview.h"
#include "mocap_progress.h"
#include "mocap_rotate.h"
#include "mocap_session.h"
#include "platform.h"
#include "tasks.h"
#include "ui.h"
#include "ui_mocap_progress.h"
#include "video_in.h"

// --- Progress ------------------------------------------------------------------------------------------------------------
static int g_task;

// "Etapa 3 de 8" and the time left in words (what the tab and the task's detail say)
static void remaining_text(const MprStatus* st, char* out, size_t cap) {
    char t[48];
    task_format_remaining(st->remaining, t, sizeof t);
    if (!t[0]) snprintf(out, cap, "%s", TR("calculando o tempo restante"));
    else if (st->remaining_total) snprintf(out, cap, TR("restante %s"), t);
    else snprintf(out, cap, TR("restante %s nesta etapa"), t);
}

float ui_mocap_progress_height(float sc) { return 3 * 24 * sc + 8 * sc; }

void ui_mocap_progress_draw(App* app, MocapSession* ms, float sc) {
    (void)app;
    MocapProgress* p = ms_progress(ms);
    if (!p || !ms_busy(ms)) return;
    MprStatus st;
    mpr_status(p, tl_time_seconds(), &st);
    // the step: "Etapa 3 de 8: ExMR: pontos 2D do corpo" (a batch: the take)
    char head[256];
    snprintf(head, sizeof head, TR("Etapa %d de %d: %s"), st.step, st.steps, st.label);
    if (st.items > 1) {
        size_t l = strlen(head);
        snprintf(head + l, sizeof head - l, TR(" (take %d de %d)"), st.item, st.items);
    }
    igTextUnformatted(head, NULL);
    // the whole queue, Cancelar beside it
    char left[96], el[48], over[256];
    remaining_text(&st, left, sizeof left);
    task_format_duration(st.elapsed, el, sizeof el);
    snprintf(over, sizeof over, TR("%.0f%%  ·  %s  ·  %s decorridos"), st.fraction * 100.0f, left, el);
    float cancel_w = igCalcTextSize(TR("Cancelar"), NULL, false, -1).x + 16 * sc;
    igProgressBar(st.fraction, V2(-cancel_w - 6 * sc, 0), over);
    igSameLine(0, 6 * sc);
    if (igButton(TR("Cancelar"), V2(cancel_w, 0))) ms_cancel(ms);
    // the step: the worker's count, or back and forth while it says none (a model loading, "0/N")
    char step[320];
    if (st.step_fraction >= 0 && p->total > 0 && st.items <= 1)
        snprintf(step, sizeof step, "%s  %.0f/%.0f", st.message[0] ? st.message : st.label, p->current, p->total);
    else snprintf(step, sizeof step, "%s", st.message[0] ? st.message : st.label);
    igPushStyleColor_Vec4(ImGuiCol_PlotHistogram, (ImVec4_c){ 0.35f, 0.55f, 0.75f, 1 });
    igProgressBar(st.step_fraction >= 0 ? st.step_fraction : -1.0f * (float)igGetTime(), V2(-1, 0), step);
    igPopStyleColor(1);
}

void ui_mocap_progress_tick(App* app, MocapSession* ms) {
    (void)app;
    bool busy = ms_busy(ms);
    if (!busy) {
        if (g_task) task_end(g_task), g_task = 0;
        return;
    }
    MocapProgress* p = ms_progress(ms);
    if (!p) return;
    if (!g_task || !task_alive(g_task)) g_task = task_begin(p->title ? p->title : N_("Mocap: reconstruindo em 3D"), TASK_CANCELLABLE);
    if (!g_task) return;
    if (task_cancel_requested(g_task)) {
        ms_cancel(ms);
        task_end(g_task), g_task = 0;
        return;
    }
    if (p->title) task_set_name(g_task, p->title);
    MprStatus st;
    mpr_status(p, tl_time_seconds(), &st);
    char t[48], detail[TASK_DETAIL_LEN];
    task_format_remaining(st.remaining, t, sizeof t);
    if (t[0] && st.remaining_total) snprintf(detail, sizeof detail, TR("Etapa %d de %d · %s"), st.step, st.steps, t);
    else snprintf(detail, sizeof detail, TR("Etapa %d de %d"), st.step, st.steps);
    task_set_detail(g_task, detail);
    task_set_progress(g_task, st.fraction);
}

// --- Opening the engine ---------------------------------------------------------------------------------------------------
typedef struct EngOpen {
    char source[1024], home[1024];
    MocapEngine eng;
    bool ok;
    char err[1024];
    volatile int32_t done;
    TlThread* th;
} EngOpen;
static EngOpen* g_open;

static int open_thread(void* arg) {
    EngOpen* o = arg;
    o->ok = mocap_engine_open(&o->eng, o->source, o->home[0] ? o->home : NULL, o->err, sizeof o->err) &&
            mocap_engine_check(&o->eng, o->err, sizeof o->err);
    tl_atomic_store(&o->done, 1);
    return 0;
}

bool ui_mocap_engine_opening(void) { return g_open != NULL; }

void ui_mocap_engine_open_async(MocapSession* ms, const char* source, const char* home) {
    if (g_open) return;
    EngOpen* o = calloc(1, sizeof *o);
    if (!o) return;
    snprintf(o->source, sizeof o->source, "%s", source ? source : "");
    snprintf(o->home, sizeof o->home, "%s", home ? home : "");
    ms->engine_ok = false;
    snprintf(ms->status, sizeof ms->status, "%s", TR("Abrindo o motor do mocap..."));
    o->th = tl_thread_start(open_thread, o);
    if (!o->th) { // no thread: here, as before
        open_thread(o);
        g_open = o;
        ui_mocap_engine_open_poll(ms, true);
        return;
    }
    g_open = o;
}

void ui_mocap_engine_open_poll(MocapSession* ms, bool wait) {
    EngOpen* o = g_open;
    if (!o) return;
    if (!wait && !tl_atomic_load(&o->done)) return;
    if (o->th) tl_thread_join(o->th);
    ms->eng = o->eng;
    ms->engine_ok = o->ok;
    snprintf(ms->status, sizeof ms->status, "%s", o->ok ? "" : o->err);
    free(o);
    g_open = NULL;
}

// --- Turning the video ---------------------------------------------------------------------------------------------------
static struct {
    MocapPreview pv;     // the preview's frames (mocap_preview.h)
    bool pv_ready;
    bool pv_home;        // the preview copy was asked with the engine's folder
    int vw, vh;
    MrotGuess* guess;
    char guessed[1024];  // the video the look was for
    int suggestion;      // -1 looking, 0 nothing to say, 90 180 270
    bool dismissed;
    int file_rotation;   // the turn the file keeps (video_in applies it)
    TlImage frame;       // the turned frame shown
    int src_rev, src_frame, rot;
    const TlImage* src;
} g_rot = { .suggestion = 0, .src_rev = -1 };

static void preview_open(MocapSession* ms) {
    if (!g_rot.pv_ready) mpv_init(&g_rot.pv), g_rot.pv_ready = true;
    const char* v = ms_preview_video(ms);
    const VideoInfo* vi = video_info(v, VIDEO_MOVIE);
    g_rot.pv_home = ms->engine_ok && ms->eng.home[0];
    mpv_open(&g_rot.pv, v, vi ? vi->frame_count : 0, vi ? vi->fps : 30, vi ? vi->width : 0, vi ? vi->height : 0,
             g_rot.pv_home ? ms->eng.home : NULL);
}

void ui_mocap_preview_show(MocapSession* ms, int k, TlImage* dst) {
    if (!g_rot.pv_ready || strcmp(g_rot.pv.video, ms_preview_video(ms))) preview_open(ms);
    mpv_show(&g_rot.pv, k, tl_time_seconds(), dst, false);
}

int ui_mocap_preview_shown(const TlImage* dst) { return mpv_shown(dst); }

bool ui_mocap_preview_proxy_ready(void) { return g_rot.pv_ready && g_rot.pv.proxy_ready; }

void ui_mocap_rotate_opened(App* app, MocapSession* ms, const VideoInfo* vi) {
    (void)app;
    preview_open(ms);
    g_rot.file_rotation = vi ? vi->rotation : 0;
    g_rot.dismissed = false;
    g_rot.src_rev = -1;
    if (g_rot.guess) mrot_guess_free(g_rot.guess), g_rot.guess = NULL;
    snprintf(g_rot.guessed, sizeof g_rot.guessed, "%s", ms_preview_video(ms));
    g_rot.suggestion = -1;
    // TLENDER_MOCAP_NO_ROTATE_GUESS=1: no look (the tests that do not want the networks loaded)
    const char* off = getenv("TLENDER_MOCAP_NO_ROTATE_GUESS");
    if (off && off[0] == '1') {
        g_rot.suggestion = 0;
        return;
    }
    g_rot.guess = mrot_guess_start(g_rot.guessed, vi ? vi->frame_count : 0);
    if (!g_rot.guess) g_rot.suggestion = 0;
}

void ui_mocap_rotate_tick(App* app, MocapSession* ms) {
    (void)app;
    if (g_rot.pv_ready) {
        if (mpv_poll(&g_rot.pv)) tl_log(TL_LOG_INFO, "mocap: cópia de prévia pronta: %s", g_rot.pv.proxy);
        // the engine opened after the video: the preview copy now
        if (!g_rot.pv_home && ms->engine_ok && ms->eng.home[0] && ms->video[0]) preview_open(ms);
    }
    if (!g_rot.guess) return;
    float score[4];
    char note[256];
    int s = 0;
    if (!mrot_guess_done(g_rot.guess, &s, score, note, sizeof note)) return;
    mrot_guess_free(g_rot.guess);
    g_rot.guess = NULL;
    if (strcmp(g_rot.guessed, ms_preview_video(ms))) return; // another video meanwhile
    g_rot.suggestion = s;
    tl_log(TL_LOG_INFO, "mocap: olhar a rotação de %s: 0° %.3f, 90° %.3f, 180° %.3f, 270° %.3f -> %d%s%s", g_rot.guessed, score[0], score[1],
           score[2], score[3], s, note[0] ? "; " : "", note);
}

int ui_mocap_rotate_suggestion(void) { return g_rot.suggestion; }

void ui_mocap_rotate_set(App* app, MocapSession* ms, int degrees) {
    (void)app;
    if (ms_busy(ms)) return;
    ms_set_rotation(ms, ms_preview_video(ms), degrees);
    g_rot.src_rev = -1;
}

float ui_mocap_rotate_height(float sc) { return 2 * 26 * sc; }

void ui_mocap_rotate_bar(App* app, MocapSession* ms, float sc) {
    if (!ms->video[0]) return;
    bool busy = ms_busy(ms);
    igBeginDisabled(busy);
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Girar:"), NULL);
    igSameLine(0, 6 * sc);
    if (igButton(TR("-90°"), V2(0, 0))) ui_mocap_rotate_set(app, ms, ms->rotation + 270);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Girar 90° para a esquerda (sentido anti-horário)"));
    igSameLine(0, 4 * sc);
    if (igButton(TR("+90°"), V2(0, 0))) ui_mocap_rotate_set(app, ms, ms->rotation + 90);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Girar 90° para a direita (sentido horário)"));
    igSameLine(0, 4 * sc);
    if (igButton("180°", V2(0, 0))) ui_mocap_rotate_set(app, ms, ms->rotation + 180);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Virar de cabeça para baixo"));
    igSameLine(0, 10 * sc);
    if (ms->rotation) {
        igTextColored((ImVec4_c){ 0.95f, 0.8f, 0.4f, 1 }, TR("girado %d°"), ms->rotation);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("O motor recebe uma cópia girada do vídeo (feita uma vez, sem perda visível). O mesmo vídeo girado de outro "
                                  "jeito é outro projeto."));
        igSameLine(0, 6 * sc);
        if (igSmallButton(TR("Original"))) ui_mocap_rotate_set(app, ms, 0);
    } else igTextDisabled("%s", TR("como no arquivo"));
    if (g_rot.file_rotation) {
        igSameLine(0, 10 * sc);
        igTextDisabled(TR("(o arquivo guarda %d°, já aplicado)"), g_rot.file_rotation);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Celular em retrato: a rotação que o arquivo guarda já vale na prévia e no motor."));
    }
    igEndDisabled();
    // the look: a person on its side or upside down
    if (g_rot.suggestion < 0) {
        igTextDisabled("%s", TR("Olhando se o vídeo está de pé..."));
    } else if (g_rot.suggestion > 0 && !g_rot.dismissed && g_rot.suggestion != ms->rotation && !busy) {
        const char* text = g_rot.suggestion == 180 ? TR("O vídeo parece estar de cabeça para baixo: girar 180°?")
                           : g_rot.suggestion == 90 ? TR("O vídeo parece estar de lado: girar 90° para a direita?")
                                                    : TR("O vídeo parece estar de lado: girar 90° para a esquerda?");
        igAlignTextToFramePadding();
        igTextColored((ImVec4_c){ 1, 0.75f, 0.35f, 1 }, "%s", text);
        igSameLine(0, 8 * sc);
        if (igSmallButton(TR("Girar"))) ui_mocap_rotate_set(app, ms, g_rot.suggestion);
        igSameLine(0, 4 * sc);
        if (igSmallButton(TR("Não"))) g_rot.dismissed = true;
    }
}

TlImage* ui_mocap_rotate_frame(MocapSession* ms, TlImage* src) {
    if (!ms->rotation || !src->texels) return src;
    if (g_rot.src == src && g_rot.src_rev == src->revision && g_rot.src_frame == src->anim_frame && g_rot.rot == ms->rotation && g_rot.frame.texels)
        return &g_rot.frame;
    uint32_t* t = malloc(sizeof(uint32_t) * (size_t)src->width * src->height);
    if (!t) return src;
    mrot_pixels(src->texels, src->width, src->height, ms->rotation, true, t);
    free(g_rot.frame.texels);
    g_rot.frame.texels = t;
    mrot_size(src->width, src->height, ms->rotation, &g_rot.frame.width, &g_rot.frame.height);
    snprintf(g_rot.frame.path, sizeof g_rot.frame.path, "mocap-engine://frame-turned");
    g_rot.frame.revision++;
    g_rot.src = src, g_rot.src_rev = src->revision, g_rot.src_frame = src->anim_frame, g_rot.rot = ms->rotation;
    return &g_rot.frame;
}
