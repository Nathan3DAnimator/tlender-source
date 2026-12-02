// Saving renders: Image > Save As (Shift+Alt+S) in any format of the Output properties, and the animation render
// (Ctrl+F12) into image files ("//render/####.png") or one movie ("//render/0001-0250.mp4"), like Blender.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "crashlog.h"
#include "i18n.h"
#include "imageout.h"
#include "app_crypto.h"
#include "deep_exr.h"
#include "io_common.h"
#include "platform.h"
#include "render.h"
#include "rt_engine.h"
#include "texpaint.h"
#include "videoout.h"
#include "render_view.h"
#include "seq_render.h"
#include "app_audio.h"

// The folder Blender's "//" stands for: the .tlend's, or Documents for an unsaved scene.
void app_output_base_dir(const App* app, char* out, size_t cap) {
    if (app->filepath[0]) {
        io_dirname(app->filepath, out, cap);
        return;
    }
    const char* home = getenv("USERPROFILE");
    if (home && home[0]) snprintf(out, cap, "%s\\Documents", home);
    else snprintf(out, cap, ".");
}

// Creates every missing folder of a file's path.
static bool make_parent_dirs(const char* path) {
    char dir[TL_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    char* last = NULL;
    for (char* p = dir; *p; p++)
        if (*p == '/' || *p == '\\') last = p;
    if (!last) return true;
    *last = '\0';
    for (char* p = dir; *p; p++) {
        if ((*p == '/' || *p == '\\') && p > dir && p[-1] != ':') {
            char c = *p;
            *p = '\0';
            io_make_dir(dir);
            *p = c;
        }
    }
    return io_make_dir(dir);
}

static bool file_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

// Writes the shown render (the denoised image when there is one) in the format of o.
static int out_extras(OutChannel* ex, const CryptoOut* crypto, const float* volume);

bool app_render_write_image(App* app, const char* path, const OutputSettings* o, char* err, size_t cap) {
    if (app->seq_out.active && app->seq_out.px && !app_has_render(app)) { // the sequencer's image (seq_make)
        bool opaque = true;
        for (size_t i = 0; i < (size_t)app->seq_out.w * app->seq_out.h && opaque; i++) opaque = app->seq_out.alpha[i] >= 1.0f;
        OutImage sim = { app->seq_out.w, app->seq_out.h, app->seq_out.linear, app->seq_out.display,
                         opaque ? NULL : app->seq_out.alpha, "ViewLayer" };
        make_parent_dirs(path);
        char e[160] = "";
        bool ok = image_write(path, &sim, o, e, sizeof e);
        if (!ok) snprintf(err, cap, "%s", TR(e));
        return ok;
    }
    int w = app->render_status.width, h = app->render_status.height;
    if (!app_has_render(app) || !app->render_color || w <= 0 || h <= 0) {
        snprintf(err, cap, "%s", TR("Nenhuma renderização"));
        return false;
    }
    const float* shown = app->render_is_denoised ? app->render_denoised : app->render_color;
    shown = app_render_beauty(app, shown, w, h, true); // Grease Pencil over the engine's image
    if (app_comp_render_active(app)) { // the composite, once the compositor has it (the saved image carries the composition)
        bool waiting = false;
        const float* comp = app_comp_render_result(app, shown, app->render_color, app->render_albedo, app->render_normal, w, h,
                                                   &waiting);
        if (comp) shown = comp;
    }
    const float* premult = shown; // before the straight color of a transparent film: the deep EXR's color
    float* display = malloc((size_t)w * h * 3 * sizeof(float));
    if (!display) {
        snprintf(err, cap, "%s", TR("Memória insuficiente para salvar a imagem"));
        return false;
    }
    ColorView view = render_color_view(&app->scene.render);
    // Film > Transparent: the files take the straight color and the alpha (RGBA formats; RGB keeps the image over black)
    float* straight = app_render_film_alpha(app) ? app_render_straight(app, shown) : NULL;
    if (straight) shown = straight;
    cm_display_image_f(&view, shown, w, h, display);
    OutImage im = { w, h, shown, display, straight ? app_render_shown_alpha(app) : NULL, "ViewLayer" };
    // Cryptomatte (M5b): the ID passes go in the multilayer EXR when the scene asks for them
    CryptoOut* crypto = o->file_format == IMF_OPEN_EXR_MULTILAYER ? crypto_out_new(&app->scene, w, h, "ViewLayer", 0) : NULL;
    crypto_out_attach(crypto, &im);
    OutChannel extras[OUT_EXTRA_MAX];
    if (o->file_format == IMF_OPEN_EXR_MULTILAYER) {
        im.extra_count = out_extras(extras, crypto, app_lighting_render_volume(app));
        im.extra = extras;
    }
    make_parent_dirs(path);
    char e[160] = "";
    bool ok = image_write(path, &im, o, e, sizeof e);
    if (!ok) snprintf(err, cap, "%s", TR(e));
    crypto_out_free(crypto);
    if (ok && (o->file_format == IMF_OPEN_EXR || o->file_format == IMF_OPEN_EXR_MULTILAYER)) { // the deep EXR beside it (P5)
        struct DeepImage* deep = scene_deep_new(&app->scene, w, h, premult, app_render_shown_alpha(app));
        if (deep) {
            char dpath[TL_PATH_MAX];
            deep_path_beside(path, dpath, sizeof dpath);
            if (!deep_exr_write(dpath, deep, o->color_depth == 32, e, sizeof e)) app_set_status(app, "%s", TR(e));
            scene_deep_free(deep);
        }
    }
    free(display);
    free(straight);
    return ok;
}

bool app_render_save_to(App* app, const char* path, const OutputSettings* o) {
    if (!app->render_is_denoised && app_has_render(app) && app->render_color) {
        // the latest samples (unless the denoised final image is shown)
        if (app->rt_job) rt_job_read(app->rt_job, app->render_color, NULL, NULL);
        else if (app->gpu_job) gpu_render_read(app->gpu_job, app->render_color, NULL, NULL);
        else render_read(app->render_job, app->render_color, NULL, NULL);
        app_scenes_render_composite(app); // the embedded scenes' layers over the samples read again
    }
    char err[192] = "";
    if (!app_render_write_image(app, path, o, err, sizeof err)) {
        app_set_status(app, TR("Erro ao salvar %s: %s"), path, err);
        return false;
    }
    snprintf(app->render_path, sizeof app->render_path, "%s", path);
    app_set_status(app, TR("Imagem salva: %s"), path);
    return true;
}

// The channels a multilayer EXR carries besides the image: the Cryptomatte passes and the Volume pass (S36). Returns
// how many were written to ex (OUT_EXTRA_MAX of them).
static int out_extras(OutChannel* ex, const CryptoOut* crypto, const float* volume) {
    int n = 0;
    for (int i = 0; crypto && i < crypto->nch && n < OUT_EXTRA_MAX; i++) ex[n++] = crypto->ch[i];
    static const char* const C[3] = { "R", "G", "B" };
    for (int k = 0; volume && k < 3 && n < OUT_EXTRA_MAX; k++) {
        snprintf(ex[n].name, sizeof ex[n].name, "ViewLayer.Volume.%s", C[k]);
        ex[n].data = volume + k;
        ex[n].stride = 3;
        n++;
    }
    return n;
}

// --- Animation render ------------------------------------------------------------------------------------------------
// Each frame's file (or movie frame) is written on a thread while the next frame renders (0.11: the PNG of a 1080p
// frame took longer than a Real-Time frame). One write at a time, in order: the next one waits for the last.
typedef struct AnimWrite {
    float* linear;     // the frame (a copy: the render buffers go on to the next frame; straight with an alpha)
    float* alpha;      // Film > Transparent: the frame's alpha (NULL: opaque)
    uint8_t* rgba;     // the movie's frame
    int w, h;
    ColorView view;
    OutputSettings out;
    struct VideoWriter* video;
    CryptoOut* crypto; // the frame's Cryptomatte passes (multilayer EXR), NULL: none
    struct DeepImage* deep; // the frame's deep samples (written beside an EXR), NULL: none
    float* volume;     // the frame's Volume pass (multilayer EXR), NULL: none
    char path[TL_PATH_MAX];
    bool ok;
    char err[192];
} AnimWrite;
static AnimWrite g_write;
static TlThread* g_write_thread;

static int anim_write_run(void* arg) {
    AnimWrite* a = arg;
    if (a->video) a->ok = video_write_frame(a->video, a->rgba, a->err, sizeof a->err);
    else {
        float* display = malloc((size_t)a->w * a->h * 3 * sizeof(float));
        if (!display) {
            snprintf(a->err, sizeof a->err, "%s", TR("Memória insuficiente para salvar a imagem"));
            a->ok = false;
            return 0;
        }
        cm_display_image_f(&a->view, a->linear, a->w, a->h, display);
        OutImage im = { a->w, a->h, a->linear, display, a->alpha, "ViewLayer" };
        crypto_out_attach(a->crypto, &im);
        OutChannel extras[OUT_EXTRA_MAX];
        if (a->out.file_format == IMF_OPEN_EXR_MULTILAYER) {
            im.extra_count = out_extras(extras, a->crypto, a->volume);
            im.extra = extras;
        }
        make_parent_dirs(a->path);
        char e[160] = "";
        a->ok = image_write(a->path, &im, &a->out, e, sizeof e);
        if (!a->ok) snprintf(a->err, sizeof a->err, "%s", TR(e));
        if (a->ok && a->deep) {
            char dpath[TL_PATH_MAX];
            deep_path_beside(a->path, dpath, sizeof dpath);
            a->ok = deep_exr_write(dpath, a->deep, a->out.color_depth == 32, e, sizeof e);
            if (!a->ok) snprintf(a->err, sizeof a->err, "%s", TR(e));
        }
        free(display);
    }
    return 0;
}

// Waits for the write in flight; false when it failed (the status says why and the animation stops).
static bool anim_write_wait(App* app) {
    if (!g_write_thread) return true;
    tl_thread_join(g_write_thread);
    g_write_thread = NULL;
    free(g_write.linear);
    free(g_write.alpha);
    free(g_write.rgba);
    crypto_out_free(g_write.crypto);
    g_write.crypto = NULL;
    scene_deep_free(g_write.deep);
    g_write.deep = NULL;
    free(g_write.volume);
    g_write.volume = NULL;
    g_write.linear = NULL;
    g_write.alpha = NULL;
    g_write.rgba = NULL;
    if (g_write.ok) return true;
    if (g_write.video) app_set_status(app, TR("Erro no vídeo %s: %s"), app->anim_render_prefix, g_write.err);
    else app_set_status(app, TR("Erro ao salvar %s: %s"), g_write.path, g_write.err);
    return false;
}

// Starts writing this frame on the thread (after the previous write); false: it could not (written here instead).
static bool anim_write_start(App* app, const float* shown, const char* path) {
    const RenderStatus* st = &app->render_status;
    size_t px = (size_t)st->width * st->height;
    memset(&g_write, 0, sizeof g_write);
    g_write.w = st->width;
    g_write.h = st->height;
    g_write.view = render_color_view(&app->scene.render);
    g_write.out = app->scene.render.out;
    g_write.video = app->anim_video;
    if (path) snprintf(g_write.path, sizeof g_write.path, "%s", path);
    if (g_write.video) g_write.rgba = malloc(px * 4);
    else g_write.linear = malloc(px * 12);
    if (g_write.video ? !g_write.rgba : !g_write.linear) {
        free(g_write.rgba);
        free(g_write.linear);
        g_write.rgba = NULL;
        g_write.linear = NULL;
        return false;
    }
    if (g_write.video) {
        memcpy(g_write.rgba, app->render_rgba, px * 4);
    } else if (app_render_film_alpha(app) && (g_write.alpha = malloc(px * 4)) != NULL) { // Film > Transparent
        float* straight = app_render_straight(app, shown);
        memcpy(g_write.linear, straight ? straight : shown, px * 12);
        memcpy(g_write.alpha, app_render_shown_alpha(app), px * 4);
        free(straight);
    } else {
        memcpy(g_write.linear, shown, px * 12);
    }
    if (!g_write.video && g_write.out.file_format == IMF_OPEN_EXR_MULTILAYER) // computed here: the scene is at this frame
        g_write.crypto = crypto_out_new(&app->scene, g_write.w, g_write.h, "ViewLayer", 0);
    const float* vol = !g_write.video && g_write.out.file_format == IMF_OPEN_EXR_MULTILAYER ? app_lighting_render_volume(app) : NULL;
    if (vol && (g_write.volume = malloc(px * 12)) != NULL) memcpy(g_write.volume, vol, px * 12);
    if (!g_write.video && (g_write.out.file_format == IMF_OPEN_EXR || g_write.out.file_format == IMF_OPEN_EXR_MULTILAYER))
        g_write.deep = scene_deep_new(&app->scene, g_write.w, g_write.h, shown, app_render_shown_alpha(app));
    g_write_thread = tl_thread_start(anim_write_run, &g_write);
    if (g_write_thread) return true;
    crypto_out_free(g_write.crypto);
    g_write.crypto = NULL;
    scene_deep_free(g_write.deep);
    g_write.deep = NULL;
    free(g_write.volume);
    g_write.volume = NULL;
    free(g_write.rgba);
    free(g_write.linear);
    free(g_write.alpha);
    g_write.rgba = NULL;
    g_write.linear = NULL;
    g_write.alpha = NULL;
    return false;
}

static void anim_finish(App* app, const char* msg_fmt) {
    char err[192] = "";
    rt_job_keep_scene(app->rt_job, false); // the Real-Time job's scene back to the viewport (or the view kept for F12)
    if (!anim_write_wait(app)) { // the last frame's file
        if (app->anim_video) video_close(app->anim_video, NULL, 0);
        app->anim_video = NULL;
        app->anim_render = false;
        return;
    }
    bool video = app->anim_video != NULL;
    if (video && !video_close(app->anim_video, err, sizeof err)) {
        app->anim_video = NULL;
        app->anim_render = false;
        app_set_status(app, TR("Erro ao finalizar o vídeo %s: %s"), app->anim_render_prefix, TR(err));
        return;
    }
    app->anim_video = NULL;
    app->anim_render = false;
    render_done_set(&app->render_done, app->anim_render_prefix, app->anim_render_saved, video);
    app_set_status(app, msg_fmt, app->anim_render_saved, app->anim_render_prefix);
}

// The next frame from `frame` to render: frames whose file exists are skipped when Overwrite is off (images only).
static int next_frame_to_render(App* app, int frame) {
    const RenderSettings* rs = &app->scene.render;
    if (imf_is_video(rs->out.file_format) || rs->out.use_overwrite) return frame;
    char dir[TL_PATH_MAX], path[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir);
    for (; frame <= app->scene.frame_end; frame++) {
        output_frame_path(&rs->out, dir, frame, path, sizeof path);
        if (!file_exists(path)) return frame;
        app->anim_render_skipped++;
    }
    return frame;
}

void app_anim_render_frame_done(App* app, const float* shown) {
    const RenderStatus* st = &app->render_status;
    const RenderSettings* rs = &app->scene.render;
    if (st->cancelled) {
        anim_finish(app, TR("Animação interrompida: %d quadro(s) salvos em %s"));
        return;
    }
    char err[192] = "";
    if (!anim_write_wait(app)) { // the previous frame's file failed: the animation stops there
        if (app->anim_video) video_close(app->anim_video, NULL, 0);
        app->anim_video = NULL;
        app->anim_render = false;
        return;
    }
    if (imf_is_video(rs->out.file_format)) {
        if (!app->anim_video) { // opened on the first frame, when its size is known
            // the scene's sound over the movie's frames (the sequencer's strips), when the format takes a track
            int64_t an = 0;
            float* sound = NULL;
            int arate = video_audio_rate_used(&rs->out), ach = rs->out.audio_channels == 1 ? 1 : 2;
            if (video_audio_codec_used(&rs->out) != ACODEC_NONE && app_audio_has_sound(app))
                sound = app_audio_render_range(app, app->scene.frame_start, app->scene.frame_end, arate, ach, &an);
            VideoAudio track = { sound, an, arate, ach };
            app->anim_video = video_open_av(app->anim_render_prefix, &rs->out, st->width, st->height, app->scene.fps,
                                            sound ? &track : NULL, err, sizeof err);
            free(sound);
            if (!app->anim_video) {
                app->anim_render = false;
                app_set_status(app, TR("Erro ao criar o vídeo %s: %s"), app->anim_render_prefix, TR(err));
                return;
            }
        }
        if (!anim_write_start(app, shown, NULL) && !video_write_frame(app->anim_video, app->render_rgba, err, sizeof err)) {
            video_close(app->anim_video, NULL, 0);
            app->anim_video = NULL;
            app->anim_render = false;
            app_set_status(app, TR("Erro no vídeo %s: %s"), app->anim_render_prefix, TR(err));
            return;
        }
    } else {
        char dir[TL_PATH_MAX], path[TL_PATH_MAX];
        app_output_base_dir(app, dir, sizeof dir);
        output_frame_path(&rs->out, dir, app->scene.frame_current, path, sizeof path);
        // on the thread (the composite, when there is one, is `shown` already); without a thread, here
        if (!anim_write_start(app, shown, path) && !app_render_write_image(app, path, &rs->out, err, sizeof err)) {
            app->anim_render = false;
            app_set_status(app, TR("Erro ao salvar %s: %s"), path, err);
            return;
        }
        snprintf(app->anim_render_prefix, sizeof app->anim_render_prefix, "%s", path);
    }
    app->anim_render_saved++;
    app->anim_last_frame = app->scene.frame_current; // the temporal denoise goes on from it into the next frame
    int next = next_frame_to_render(app, app->scene.frame_current + 1);
    if (next <= app->scene.frame_end) {
        app_set_frame(app, next);
        // next frame (keeps the animation state). From inside a UI frame the start is deferred to between frames
        // (app_render_start): a job that fails to start ends the animation there (app_anim_render_start_failed)
        app_render_start(app);
    } else {
        anim_finish(app, TR("Animação concluída: %d quadros em %s"));
    }
}

void app_render_animation(App* app) {
    if (app->anim_render) return;
    if (app_seq_render_begin(app, true)) return; // the edit's frames (Post Processing > Sequencer): no camera needed
    texpaint_images_refresh(&app->scene); // the painted texture sets' images up to date
    if (render_find_camera(&app->scene) < 0) {
        app_set_status(app, TR("A cena não tem câmera"));
        return;
    }
    RenderSettings* rs = &app->scene.render;
    output_settings_validate(&rs->out);
    char dir[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir);
    app->render_done.valid = false;
    app->anim_render_saved = 0;
    app->anim_render_skipped = 0;
    app->anim_last_frame = -2147483647; // none yet: the first frame starts the histories
    if (imf_is_video(rs->out.file_format)) {
        const char* why = NULL;
        if (video_backend(rs->out.video_container, rs->out.video_codec, &why) == VBACK_NONE) {
            app_set_status(app, "%s", TR(why ? why : "Formato de vídeo indisponível"));
            return;
        }
        output_movie_path(&rs->out, dir, app->scene.frame_start, app->scene.frame_end,
                          video_extension(rs->out.video_container), app->anim_render_prefix,
                          sizeof app->anim_render_prefix);
        make_parent_dirs(app->anim_render_prefix);
    } else {
        output_frame_path(&rs->out, dir, app->scene.frame_start, app->anim_render_prefix, sizeof app->anim_render_prefix);
        make_parent_dirs(app->anim_render_prefix);
    }
    int first = next_frame_to_render(app, app->scene.frame_start);
    if (first > app->scene.frame_end) {
        app_set_status(app, TR("Todos os quadros já existem (Sobrescrever desligado)"));
        return;
    }
    app->playing = false;
    app->anim_render = true;
    app->anim_video = NULL;
    app_set_frame(app, first);
    tl_log_action("renderizar animação (Ctrl+F12)");
    // Started between frames when asked from a menu, a button or a key (inside the UI frame): checking for a job right
    // after the call saw none (the first time) and turned the animation off, so only one image came out
    // (app_anim_render_start_failed ends it when the job cannot start)
    app_render_start(app);
}

void app_anim_render_start_failed(App* app) {
    if (app->anim_render) anim_finish(app, TR("Animação interrompida: %d quadro(s) salvos em %s"));
}

bool app_render_save(App* app) {
    if (app->seq_out.active && app->seq_out.px) { // the sequencer's image
        app->render_save_open = true;
        return true;
    }
    if (!app_has_render(app) || !app->render_color) return false;
    app->render_save_open = true;
    return true;
}

// --- The sequencer's render (Post Processing > Sequencer) --------------------------------------------------------------
// As Blender: with picture strips in the sequencer, F12 shows the edit's frame (no camera needed) and Ctrl+F12 writes
// the edit's frames (and its sound, in a movie). One frame per UI frame, so the window keeps drawing; the render window
// shows the last one.

void app_seq_render_free(App* app) {
    if (app->seq_out.video) video_close(app->seq_out.video, NULL, 0);
    free(app->seq_out.px);
    free(app->seq_out.display);
    free(app->seq_out.linear);
    free(app->seq_out.alpha);
    free(app->seq_out.rgba);
    memset(&app->seq_out, 0, sizeof app->seq_out);
}

static float srgb_to_linear1(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

// The frame into the buffers (and the render window's texture when show)
static bool seq_make(App* app, int frame, bool show) {
    int w = app->seq_out.w, h = app->seq_out.h;
    SeqRenderOptions o = { w, h, 1.0f, true };
    seq_render_frame(&app->scene, frame, &o, app->seq_out.px);
    seq_frame_flatten(app->seq_out.px, w, h, app->seq_out.rgba, NULL);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        const float* p = app->seq_out.px + i * 4;
        float a = fminf(fmaxf(p[3], 0.0f), 1.0f);
        app->seq_out.alpha[i] = a;
        for (int c = 0; c < 3; c++) {
            float s = a > 0.0f ? fminf(fmaxf(p[c] / a, 0.0f), 1.0f) : 0.0f; // straight, as the files keep it
            app->seq_out.display[i * 3 + c] = s;
            app->seq_out.linear[i * 3 + c] = srgb_to_linear1(s);
        }
    }
    if (show) {
        app->render_tex.mipmaps = true;
        render_texture_upload(&app->vk, &app->render_tex, app->seq_out.rgba, (uint32_t)w, (uint32_t)h);
        app->seq_out.last_show = tl_time_seconds();
    }
    return true;
}

bool app_seq_render_begin(App* app, bool animation) {
    if (!seq_render_active(&app->scene)) return false;
    if (app->seq_out.running) return true;
    app->render_done.valid = false;
    app_render_clear(app); // the 3D render's result is replaced
    app_seq_render_free(app);
    int w, h;
    seq_render_size(&app->scene, &w, &h);
    app->seq_out.w = w, app->seq_out.h = h;
    app->seq_out.px = malloc(sizeof(float) * 4 * (size_t)w * h);
    app->seq_out.display = malloc(sizeof(float) * 3 * (size_t)w * h);
    app->seq_out.linear = malloc(sizeof(float) * 3 * (size_t)w * h);
    app->seq_out.alpha = malloc(sizeof(float) * (size_t)w * h);
    app->seq_out.rgba = malloc(4 * (size_t)w * h);
    if (!app->seq_out.px || !app->seq_out.display || !app->seq_out.linear || !app->seq_out.alpha || !app->seq_out.rgba) {
        app_seq_render_free(app);
        app_set_status(app, "%s", TR("Memória insuficiente para o render do sequenciador"));
        return true;
    }
    app->seq_out.active = true;
    app->show_render = true;
    app->seq_out.t0 = tl_time_seconds();
    if (!animation) {
        tl_log_action("renderizar imagem do sequenciador (F12)");
        seq_make(app, app->scene.frame_current, true);
        app->seq_out.elapsed = tl_time_seconds() - app->seq_out.t0;
        app->seq_out.frame = app->seq_out.first = app->seq_out.last = app->scene.frame_current;
        app_set_status(app, TR("Sequenciador: quadro %d renderizado em %.2f s (%dx%d)"), app->scene.frame_current,
                       app->seq_out.elapsed, w, h);
        return true;
    }
    RenderSettings* rs = &app->scene.render;
    output_settings_validate(&rs->out);
    char dir[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir);
    app->seq_out.first = app->scene.frame_start;
    app->seq_out.last = app->scene.frame_end;
    if (imf_is_video(rs->out.file_format)) {
        const char* why = NULL;
        if (video_backend(rs->out.video_container, rs->out.video_codec, &why) == VBACK_NONE) {
            app_set_status(app, "%s", TR(why ? why : "Formato de vídeo indisponível"));
            app->seq_out.active = false;
            return true;
        }
        output_movie_path(&rs->out, dir, app->seq_out.first, app->seq_out.last, video_extension(rs->out.video_container),
                          app->seq_out.path, sizeof app->seq_out.path);
        make_parent_dirs(app->seq_out.path);
        int64_t an = 0;
        float* sound = NULL;
        int arate = video_audio_rate_used(&rs->out), ach = rs->out.audio_channels == 1 ? 1 : 2;
        if (video_audio_codec_used(&rs->out) != ACODEC_NONE && app_audio_has_sound(app))
            sound = app_audio_render_range(app, app->seq_out.first, app->seq_out.last, arate, ach, &an);
        VideoAudio track = { sound, an, arate, ach };
        char err[192] = "";
        app->seq_out.video = video_open_av(app->seq_out.path, &rs->out, w, h, app->scene.fps, sound ? &track : NULL, err,
                                           sizeof err);
        free(sound);
        if (!app->seq_out.video) {
            app_set_status(app, TR("Erro ao criar o vídeo %s: %s"), app->seq_out.path, TR(err));
            app->seq_out.active = false;
            return true;
        }
    }
    tl_log_action("renderizar animação do sequenciador (Ctrl+F12)");
    app->seq_out.anim = app->seq_out.running = true;
    app->seq_out.frame = app->seq_out.first;
    return true;
}

static void seq_finish(App* app, bool stopped) {
    char err[192] = "";
    bool ok = true;
    if (app->seq_out.video) {
        ok = video_close(app->seq_out.video, err, sizeof err);
        app->seq_out.video = NULL;
    }
    app->seq_out.running = false;
    if (ok) render_done_set(&app->render_done, app->seq_out.path, app->seq_out.saved,
                            imf_is_video(app->scene.render.out.file_format));
    app->seq_out.elapsed = tl_time_seconds() - app->seq_out.t0;
    if (!ok) app_set_status(app, TR("Erro ao finalizar o vídeo %s: %s"), app->seq_out.path, TR(err));
    else if (stopped)
        app_set_status(app, TR("Sequenciador interrompido: %d quadro(s) salvos em %s"), app->seq_out.saved, app->seq_out.path);
    else
        app_set_status(app, TR("Sequenciador: %d quadros em %.1f s, %s"), app->seq_out.saved, app->seq_out.elapsed,
                       app->seq_out.path);
}

void app_seq_render_tick(App* app) {
    if (!app->seq_out.running) return;
    const RenderSettings* rs = &app->scene.render;
    int f = app->seq_out.frame;
    bool last = f >= app->seq_out.last;
    bool show = last || tl_time_seconds() - app->seq_out.last_show > 0.25;
    if (!seq_make(app, f, show)) {
        seq_finish(app, true);
        return;
    }
    char err[192] = "";
    if (app->seq_out.video) {
        if (!video_write_frame(app->seq_out.video, app->seq_out.rgba, err, sizeof err)) {
            app_set_status(app, TR("Erro no vídeo %s: %s"), app->seq_out.path, TR(err));
            seq_finish(app, true);
            return;
        }
    } else {
        char dir[TL_PATH_MAX];
        app_output_base_dir(app, dir, sizeof dir);
        output_frame_path(&rs->out, dir, f, app->seq_out.path, sizeof app->seq_out.path);
        make_parent_dirs(app->seq_out.path);
        bool opaque = true;
        for (size_t i = 0; i < (size_t)app->seq_out.w * app->seq_out.h && opaque; i++) opaque = app->seq_out.alpha[i] >= 1.0f;
        OutImage im = { app->seq_out.w, app->seq_out.h, app->seq_out.linear, app->seq_out.display,
                        opaque ? NULL : app->seq_out.alpha, "ViewLayer" };
        char e[160] = "";
        if (!image_write(app->seq_out.path, &im, &rs->out, e, sizeof e)) {
            app_set_status(app, TR("Erro ao salvar %s: %s"), app->seq_out.path, TR(e));
            seq_finish(app, true);
            return;
        }
    }
    app->seq_out.saved++;
    app->seq_out.frame = f + 1;
    if (last) seq_finish(app, false);
}

void app_seq_render_stop(App* app) {
    if (app->seq_out.running) seq_finish(app, true);
}
