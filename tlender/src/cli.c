// Tlender without a window (cli.h): --render, --bake, --queue, --export.
#include "cli.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "texgraph.h"
#include "anim.h"
#include "api_ref.h"
#include "colormgmt.h"
#include "fileio.h"
#include "gpencil_render.h"
#include "gpu_render.h"
#include "granular.h"
#include "hair_dynamics.h"
#include "i18n.h"
#include "imageout.h"
#include "app_crypto.h"
#include "deep_exr.h"
#include "io_abc.h"
#include "io_common.h"
#include "io_fbx.h"
#include "io_gltf.h"
#include "io_obj.h"
#include "io_usd.h"
#include "particles.h"
#include "platform.h"
#include "platform_files.h"
#include "prefs.h"
#include "render.h"
#include "rt_engine.h"
#include "scene.h"
#include "shots.h"
#include "takes.h"
#include "sim.h"
#include "image.h"
#include "videoout.h"
#include "sim_bake.h"
#include "render_layers.h"
#include "scene_embed.h"
#include "scene_layers.h"
#include "scene_set.h"
#include "op_registry.h"
#include "script.h"

static FILE* g_log;
static int g_stop_after = -1;
static GpuDevice g_dev;
static bool g_dev_tried, g_dev_ok, g_rt_ready;

static void say(const char* fmt, ...) {
    char line[1400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    fflush(stdout);
    if (g_log) {
        fprintf(g_log, "%s\n", line);
        fflush(g_log);
    }
}

void cli_stop_after(int frames) { g_stop_after = frames; }

void cli_shutdown(void) {
    if (g_dev_ok) {
        // always: the Real-Time engine's pipeline cache is made with the device (rt_device_set_pipeline_cache), used or not
        rt_device_release(&g_dev);
        gpu_device_destroy(&g_dev);
    }
    g_dev_ok = g_dev_tried = g_rt_ready = false;
    if (g_log) fclose(g_log);
    g_log = NULL;
}

// The GPU device, made once (the kernels come from the program's cache on disk, as in the window).
static GpuDevice* device(void) {
    if (!g_dev_tried) {
        g_dev_tried = true;
        char err[256] = "";
        g_dev_ok = gpu_device_create_headless(&g_dev, err, sizeof err);
        if (!g_dev_ok) say(TR("GPU indisponível (%s): render na CPU"), err);
        else {
            char dir[1024], path[1100];
            if (prefs_dir(dir, sizeof dir)) {
                snprintf(path, sizeof path, "%s/gpu_pipelines.bin", dir);
                gpu_device_set_pipeline_cache(&g_dev, path);
                snprintf(path, sizeof path, "%s/rt_pipelines.bin", dir);
                rt_device_set_pipeline_cache(&g_dev, path);
            }
        }
    }
    return g_dev_ok ? &g_dev : NULL;
}

void cli_job_default(CliJob* j) {
    memset(j, 0, sizeof *j);
    j->device = -1;
    j->overwrite = -1;
}

bool cli_wanted(int argc, char** argv) {
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--render") || !strcmp(argv[i], "--bake") || !strcmp(argv[i], "--queue") || !strcmp(argv[i], "--export") ||
            !strcmp(argv[i], "--api-reference") || !strcmp(argv[i], "--help") || !strcmp(argv[i], "--python"))
            return true;
    return false;
}

int cli_split_line(char* buf, char** argv, int cap) {
    int n = 0;
    char* p = buf;
    while (*p && n < cap) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p || *p == '#') break; // the rest is a comment
        char* out = p;
        argv[n++] = out;
        bool quoted = false;
        while (*p && (quoted || (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n'))) {
            if (*p == '"') quoted = !quoted;
            else *out++ = *p;
            p++;
        }
        if (*p) p++;
        *out = '\0';
    }
    return n;
}

static bool need_value(int i, int argc, char** argv, char* err, size_t cap) {
    if (i + 1 < argc) return true;
    snprintf(err, cap, TR("falta o valor de %s"), argv[i]);
    return false;
}

bool cli_job_parse(int argc, char** argv, CliJob* j, char* err, size_t cap) {
    cli_job_default(j);
    if (cap) err[0] = '\0';
    for (int i = 0; i < argc; i++) {
        const char* a = argv[i];
        if (!strcmp(a, "--render") || !strcmp(a, "--bake")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            if (a[2] == 'b') j->bake = true;
            snprintf(j->scene, sizeof j->scene, "%s", argv[++i]);
        } else if (!strcmp(a, "--sim")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            snprintf(j->sim, sizeof j->sim, "%s", argv[++i]);
            for (char* q = j->sim; *q; q++)
                if (*q >= 'a' && *q <= 'z') *q = (char)(*q - 'a' + 'A'); // the type ids are upper case
        } else if (!strcmp(a, "--name")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            snprintf(j->name, sizeof j->name, "%s", argv[++i]);
        } else if (!strcmp(a, "--free")) j->bake_free = true;
        else if (!strcmp(a, "--frame")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            j->frame_start = j->frame_end = atoi(argv[++i]);
            j->frames_given = true;
        } else if (!strcmp(a, "--frames")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            int s = 0, e = 0;
            if (sscanf(argv[++i], "%d-%d", &s, &e) != 2 || e < s) {
                snprintf(err, cap, TR("--frames pede dois quadros, o primeiro e o último: 1-48 (veio \"%s\")"), argv[i]);
                return false;
            }
            j->frame_start = s;
            j->frame_end = e;
            j->frames_given = true;
        } else if (!strcmp(a, "--anim")) {
            j->anim = j->frames_given = true;
        } else if (!strcmp(a, "--output")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            snprintf(j->output, sizeof j->output, "%s", argv[++i]);
        } else if (!strcmp(a, "--samples") || !strcmp(a, "--percent")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            int v = atoi(argv[++i]);
            if (v <= 0) {
                snprintf(err, cap, TR("%s pede um número maior que zero"), a);
                return false;
            }
            if (a[2] == 's') j->samples = v;
            else j->percent = v;
        } else if (!strcmp(a, "--device")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            i++;
            if (!strcmp(argv[i], "cpu")) j->device = 0;
            else if (!strcmp(argv[i], "gpu")) j->device = 1;
            else {
                snprintf(err, cap, TR("--device pede cpu ou gpu (veio \"%s\")"), argv[i]);
                return false;
            }
        } else if (!strcmp(a, "--overwrite")) j->overwrite = 1;
        else if (!strcmp(a, "--keep")) j->overwrite = 0;
        else if (!strcmp(a, "--shots")) j->shots = true;
        else if (!strcmp(a, "--takes")) j->takes = true;
        else if (!strcmp(a, "--take")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            snprintf(j->take, sizeof j->take, "%s", argv[++i]);
        } else if (!strcmp(a, "--scene")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            snprintf(j->scene_name, sizeof j->scene_name, "%s", argv[++i]);
        } else if (!strcmp(a, "--view-layer")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            snprintf(j->view_layer, sizeof j->view_layer, "%s", argv[++i]);
        }
        else if (!strcmp(a, "--accum")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            j->accum = atoi(argv[++i]);
            if (j->accum < 1 || j->accum > 256) {
                snprintf(err, cap, TR("--accum pede de 1 a 256 sub-quadros (veio \"%s\")"), argv[i]);
                return false;
            }
        } else if (!strcmp(a, "--video")) {
            if (!need_value(i, argc, argv, err, cap)) return false;
            snprintf(j->video, sizeof j->video, "%s", argv[++i]);
        } else if (!strcmp(a, "--log") || !strcmp(a, "--queue")) i++; // cli_main's
        else if (!strcmp(a, "--console")) continue;
        else {
            snprintf(err, cap, TR("opção desconhecida: %s"), a);
            return false;
        }
    }
    if (!j->scene[0]) {
        snprintf(err, cap, "%s", TR("falta --render <cena.tlend> ou --bake <cena.tlend>"));
        return false;
    }
    if (j->bake && (j->shots || j->accum > 1 || j->video[0] || j->takes || j->take[0])) {
        snprintf(err, cap, "%s", TR("--shots, --takes, --take, --accum e --video só valem com --render"));
        return false;
    }
    if (j->takes && (j->take[0] || j->shots)) {
        snprintf(err, cap, "%s", TR("--takes não combina com --take nem com --shots (um shot escolhe o take dele)"));
        return false;
    }
    if (!j->bake && (j->sim[0] || j->name[0] || j->bake_free)) {
        snprintf(err, cap, "%s", TR("--sim, --name e --free só valem com --bake"));
        return false;
    }
    if (j->bake && j->sim[0] && !sim_type_find(j->sim)) {
        snprintf(err, cap, TR("--sim pede um tipo de simulação (veio \"%s\"): CLOTH, SOFTBODY, ROPE, RIGID, SMOKE, LIQUID..."), j->sim);
        return false;
    }
    return true;
}

// --- the record of a queue's finished frames ("<key in hex> <frame>" per line) ---------------------------------------

static bool done_has(const char* path, unsigned key, int frame) {
    FILE* f = path && path[0] ? tl_fopen(path, "r") : NULL;
    if (!f) return false;
    unsigned k;
    int fr;
    bool found = false;
    while (!found && fscanf(f, "%x %d", &k, &fr) == 2) found = k == key && fr == frame;
    fclose(f);
    return found;
}

static void done_add(const char* path, unsigned key, int frame) {
    FILE* f = path && path[0] ? tl_fopen(path, "a") : NULL;
    if (!f) return;
    fprintf(f, "%08x %d\n", key, frame);
    fclose(f); // closed after each frame: what is written survives an interruption
}

static unsigned line_key(const char* s) {
    unsigned h = 2166136261u;
    for (; *s; s++)
        if (*s != '\r' && *s != '\n') h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

// The scene's file, told to the simulations as the program does when it opens one: their bakes and disk caches are
// looked for (and written) next to it. "" when the job ends.
static void scene_file(const char* path) {
    sim_set_scene_file(path);
    particles_set_file_path(path);
    hair_sim_set_file_path(path);
    granular_set_file_path(path);
}

// --- one frame --------------------------------------------------------------------------------------------------------

static void folder_of(const char* path, char* out, size_t cap) {
    snprintf(out, cap, "%s", path);
    char* a = strrchr(out, '\\');
    char* b = strrchr(out, '/');
    char* cut = a > b ? a : b;
    if (cut) *cut = '\0';
    else snprintf(out, cap, ".");
}

// Renders the scene as it is (frame applied, evaluated) into linear RGB (and alpha with Film > Transparent). The caller
// frees *rgb and *alpha.
static bool render_frame_now(Scene* s, int device_choice, float** rgb, float** alpha, int* w, int* h, int* samples, const char** how,
                             char* err, size_t cap);
static bool render_frame(Scene* s, int device_choice, float** rgb, float** alpha, int* w, int* h, int* samples, const char** how, char* err,
                         size_t cap) {
    *rgb = *alpha = NULL;
    // the embedded scenes (scene_embed.h): Instance and Shadow join the scene, Background and Overlay are layers after it
    bool film = s->render.film_transparent;
    if (scene_layers_wanted_alpha(s)) s->render.film_transparent = true;
    bool emb = scene_embed_begin_render(s, true);
    bool ok = render_frame_now(s, device_choice, rgb, alpha, w, h, samples, how, err, cap);
    if (emb) scene_embed_end_render(s);
    if (ok && scene_embed_layers(s, (int[TL_MAX_EMBEDS]){ 0 }, TL_MAX_EMBEDS)) {
        bool realtime = s->render.engine == RENDER_ENGINE_REALTIME;
        bool want_gpu = realtime || (device_choice < 0 ? s->render.device == RENDER_GPU : device_choice == 1);
        int keep_dev = s->render.device;
        s->render.device = want_gpu ? RENDER_GPU : RENDER_CPU; // the layers as the scene rendered (--device)
        char lerr[192] = "";
        if (scene_layers_apply(s, want_gpu ? device() : NULL, *w, *h, 0, *rgb, *alpha, lerr, sizeof lerr) < 0) say("%s", lerr);
        s->render.device = keep_dev;
    }
    s->render.film_transparent = film;
    return ok;
}

// Grease Pencil over the frame's image (gpencil_render.h), through the scene camera
static void cli_gpencil(Scene* s, int w, int h, float* rgb, float* alpha) {
    int cam = render_find_camera(s);
    bool oom = false;
    GpRenderSnap* snap = cam >= 0 ? gp_render_snapshot(s, s->frame_current, &oom) : NULL;
    float* rgba = snap ? malloc((size_t)w * h * 4 * sizeof *rgba) : NULL;
    if (rgba) {
        RenderCamera rc;
        render_camera_from_scene(s, cam, w, h, &rc);
        size_t px = (size_t)w * h;
        for (size_t i = 0; i < px; i++) {
            memcpy(rgba + 4 * i, rgb + 3 * i, 3 * sizeof *rgba);
            rgba[4 * i + 3] = alpha ? alpha[i] : 1.0f;
        }
        gp_render_composite(snap, &rc, rgba, w, h, NULL);
        for (size_t i = 0; i < px; i++) {
            memcpy(rgb + 3 * i, rgba + 4 * i, 3 * sizeof *rgba);
            if (alpha) alpha[i] = rgba[4 * i + 3];
        }
    } else if (oom || snap) {
        say("%s", TR("Memória insuficiente: o render saiu sem o Grease Pencil"));
    }
    free(rgba);
    gp_render_snapshot_free(snap);
}

static bool render_frame_now(Scene* s, int device_choice, float** rgb, float** alpha, int* w, int* h, int* samples, const char** how,
                             char* err, size_t cap) {
    RenderStatus st;
    memset(&st, 0, sizeof st);
    bool realtime = s->render.engine == RENDER_ENGINE_REALTIME;
    bool want_gpu = realtime || (device_choice < 0 ? s->render.device == RENDER_GPU : device_choice == 1);
    GpuDevice* d = want_gpu ? device() : NULL;
    if (realtime && !d) {
        snprintf(err, cap, "%s", TR("o motor Tempo real precisa de uma GPU com ray tracing"));
        return false;
    }
    if (realtime) {
        if (!g_rt_ready) { // its shading modules (from the disk cache, or compiled now)
            rt_device_warm(d);
            while (rt_device_compiling(d)) tl_sleep_seconds(0.01);
            g_rt_ready = true;
        }
        RtJob* job = rt_job_start(d, s, NULL, err, cap);
        if (!job) return false;
        rt_job_set_scene_motion(job, s);
        rt_job_set_time_budget(job, s->render.rt.final_time);
        while (rt_job_step(job)) {}
        rt_job_status(job, &st);
        size_t px = (size_t)st.width * st.height;
        *rgb = malloc(px * 12);
        if (*rgb) rt_job_read(job, *rgb, NULL, NULL);
        if (*rgb && s->render.film_transparent && (*alpha = malloc(px * 4)) != NULL) rt_job_read_alpha(job, *alpha);
        rt_job_free(job);
        *how = "Tempo real";
    } else if (d) {
        GpuRenderJob* job = gpu_render_start(d, s, err, cap);
        if (!job) return false;
        gpu_render_wait(job);
        gpu_render_get_status(job, &st);
        size_t px = (size_t)st.width * st.height;
        *rgb = malloc(px * 12);
        if (*rgb) gpu_render_read(job, *rgb, NULL, NULL);
        if (*rgb && s->render.film_transparent && (*alpha = malloc(px * 4)) != NULL) gpu_render_read_alpha(job, *alpha);
        gpu_render_free(job);
        *how = "GPU";
    } else {
        RenderJob* job = render_start(s, 0, err, cap);
        if (!job) return false;
        for (;;) {
            render_get_status(job, &st);
            if (st.finished) break;
            tl_sleep_seconds(0.004);
        }
        size_t px = (size_t)st.width * st.height;
        *rgb = malloc(px * 12);
        if (*rgb) render_read(job, *rgb, NULL, NULL);
        if (*rgb && s->render.film_transparent && (*alpha = malloc(px * 4)) != NULL) render_read_alpha(job, *alpha);
        render_free(job);
        *how = "CPU";
    }
    if (!*rgb || st.width <= 0 || st.height <= 0) {
        free(*rgb);
        free(*alpha);
        *rgb = *alpha = NULL;
        snprintf(err, cap, "%s", TR("sem memória"));
        return false;
    }
    *w = st.width;
    *h = st.height;
    *samples = st.samples_done;
    cli_gpencil(s, st.width, st.height, *rgb, *alpha); // Grease Pencil over the engine's image
    return true;
}

// --- the frames of a job ----------------------------------------------------------------------------------------------

typedef struct FrameList { // what --video joins: the files of the frames, in the order of the cut
    char (*path)[1400];
    int count, cap;
} FrameList;

static void frames_add(FrameList* l, const char* path) {
    if (!l) return;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        char (*p)[1400] = realloc(l->path, sizeof *p * (size_t)cap);
        if (!p) return;
        l->path = p, l->cap = cap;
    }
    snprintf(l->path[l->count++], sizeof l->path[0], "%s", path);
}

// Renders frame f of the scene into its file (done before: skipped). With --accum, the frame is the average of that
// many renders at moments spread over the shutter. Returns CLI_OK, CLI_FAILED or CLI_STOPPED.
static int render_one(Scene* s, const CliJob* j, int f, const char* dir, const ColorView* view, bool overwrite, const char* done_path, unsigned key,
                      CliStats* st, FrameList* list) {
    char path[1400], err[400] = "";
    output_frame_path(&s->render.out, dir, f, path, sizeof path);
    frames_add(list, path);
    bool exists = tl_file_stat(path, NULL, NULL, NULL);
    // done before: the queue's record says so and the file is there; or, without a queue, the file is kept
    bool done = done_path && done_path[0] ? done_has(done_path, key, f) && exists : exists && !overwrite;
    if (done) {
        st->skipped++;
        say(TR("quadro %d: já feito (%s)"), f, path);
        return CLI_OK;
    }
    if (g_stop_after == 0) { // the interruption asked for (a test, TLENDER_CLI_STOP_AFTER)
        st->stopped = true;
        return CLI_STOPPED;
    }
    double t0 = tl_time_seconds();
    int accum = j->accum > 1 ? j->accum : 1;
    float* rgb = NULL;
    float* alpha = NULL;
    int w = 0, h = 0, samples = 0;
    const char* how = "";
    bool blur_was = s->render.motion_blur;
    float shutter = s->render.mb_shutter > 0.0f ? s->render.mb_shutter : 0.5f;
    for (int k = 0; k < accum; k++) {
        // sub-frame k: its moment inside the shutter, centred on the frame (one render: the frame itself)
        float t = accum > 1 ? (float)f + (((float)k + 0.5f) / (float)accum - 0.5f) * shutter : (float)f;
        s->frame_current = f;
        if (accum > 1) s->render.motion_blur = false; // the blur comes from the accumulation
        anim_evaluate_scene(s, t);
        scene_evaluate(s, -1);
        texgraph_live_install(s); // the Texture Graph outputs of this (sub-)frame, at full size
        texgraph_live_sync(s);
        float* sub = NULL;
        float* sub_a = NULL;
        int sw = 0, sh = 0, ss = 0;
        bool ok = render_frame(s, j->device, &sub, &sub_a, &sw, &sh, &ss, &how, err, sizeof err);
        s->render.motion_blur = blur_was;
        if (ok && k > 0 && (sw != w || sh != h)) ok = false, snprintf(err, sizeof err, "%s", TR("o tamanho da imagem mudou entre sub-quadros"));
        if (!ok) {
            free(sub), free(sub_a), free(rgb), free(alpha);
            say(TR("quadro %d: o render falhou: %s"), f, err);
            st->failed++;
            return CLI_FAILED;
        }
        samples += ss;
        if (k == 0) rgb = sub, alpha = sub_a, w = sw, h = sh;
        else {
            size_t n = (size_t)w * h;
            for (size_t i = 0; i < n * 3; i++) rgb[i] += sub[i];
            if (alpha && sub_a)
                for (size_t i = 0; i < n; i++) alpha[i] += sub_a[i];
            free(sub), free(sub_a);
        }
    }
    if (accum > 1) {
        size_t n = (size_t)w * h;
        float inv = 1.0f / (float)accum;
        for (size_t i = 0; i < n * 3; i++) rgb[i] *= inv;
        if (alpha)
            for (size_t i = 0; i < n; i++) alpha[i] *= inv;
        s->frame_current = f; // the scene back on the frame
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, -1);
    }
    float* disp = malloc((size_t)w * h * 12);
    bool ok = disp != NULL;
    if (ok) {
        cm_display_image_f(view, rgb, w, h, disp);
        char folder[1400];
        folder_of(path, folder, sizeof folder);
        tl_make_dirs(folder);
        OutImage im = { w, h, rgb, disp, alpha, "ViewLayer" };
        CryptoOut* crypto = s->render.out.file_format == IMF_OPEN_EXR_MULTILAYER ? crypto_out_new(s, w, h, "ViewLayer", 0) : NULL;
        crypto_out_attach(crypto, &im); // Cryptomatte (M5b), when the scene asks for it
        ok = image_write(path, &im, &s->render.out, err, sizeof err);
        crypto_out_free(crypto);
        int ff = s->render.out.file_format;
        struct DeepImage* deep = ok && (ff == IMF_OPEN_EXR || ff == IMF_OPEN_EXR_MULTILAYER) ? scene_deep_new(s, w, h, rgb, alpha) : NULL;
        if (deep) { // the deep EXR beside it (P5)
            char dpath[1400];
            deep_path_beside(path, dpath, sizeof dpath);
            ok = deep_exr_write(dpath, deep, s->render.out.color_depth == 32, err, sizeof err);
            scene_deep_free(deep);
        }
    } else snprintf(err, sizeof err, "%s", TR("sem memória"));
    free(disp);
    free(rgb);
    free(alpha);
    if (!ok) {
        say(TR("quadro %d: a imagem não pôde ser gravada: %s"), f, err);
        st->failed++;
        return CLI_FAILED;
    }
    done_add(done_path, key, f);
    st->rendered++;
    if (g_stop_after > 0) g_stop_after--;
    if (accum > 1) say(TR("quadro %d: %d x %d, %d sub-quadros (%d amostras), %s, %.2f s -> %s"), f, w, h, accum, samples, how, tl_time_seconds() - t0, path);
    else say(TR("quadro %d: %d x %d, %d amostras, %s, %.2f s -> %s"), f, w, h, samples, how, tl_time_seconds() - t0, path);
    return CLI_OK;
}

// "//x" beside the scene's file, like the Output panel's paths
static void beside_scene(const char* path, const char* dir, char* out, size_t cap) {
    if (path[0] == '/' && path[1] == '/') snprintf(out, cap, "%s/%s", dir, path + 2);
    else snprintf(out, cap, "%s", path);
}

// The frames' files, in order, into a movie (by its extension: .avi Motion JPEG, else MPEG-4 H.264).
static int write_video(const Scene* s, const char* video, const char* dir, const FrameList* l, CliStats* st) {
    char path[1400], err[300] = "";
    beside_scene(video, dir, path, sizeof path);
    OutputSettings o = s->render.out;
    size_t len = strlen(path);
    bool avi = len > 4 && (!strcmp(path + len - 4, ".avi") || !strcmp(path + len - 4, ".AVI"));
    o.file_format = IMF_FFMPEG;
    o.video_container = video_container_from_id(avi ? "AVI" : "MPEG4");
    o.video_codec = video_codec_from_id(avi ? "MJPEG" : "H264");
    o.audio_codec = ACODEC_NONE;
    const char* why = NULL;
    if (video_backend(o.video_container, o.video_codec, &why) == VBACK_NONE) {
        say(TR("vídeo: este formato não pode ser gravado nesta máquina (%s)"), why ? TR(why) : "");
        st->failed++;
        return CLI_FAILED;
    }
    char folder[1400];
    folder_of(path, folder, sizeof folder);
    tl_make_dirs(folder);
    VideoWriter* v = NULL;
    uint8_t* rgba = NULL;
    int w = 0, h = 0;
    bool ok = l->count > 0;
    if (!ok) snprintf(err, sizeof err, "%s", TR("nenhum quadro"));
    for (int i = 0; i < l->count && ok; i++) {
        TlImage im;
        memset(&im, 0, sizeof im);
        if (!image_load_file(&im, l->path[i]) || !im.texels) {
            snprintf(err, sizeof err, TR("não foi possível ler %s (%s)"), l->path[i], im.error);
            ok = false;
        } else {
            if (!v) {
                w = im.width, h = im.height;
                rgba = malloc((size_t)w * h * 4);
                v = rgba ? video_open(path, &o, w, h, s->fps > 0.0f ? (double)s->fps : 24.0, err, sizeof err) : NULL;
                ok = v != NULL;
            } else if (im.width != w || im.height != h) {
                snprintf(err, sizeof err, TR("%s tem outro tamanho (%d x %d, o vídeo é %d x %d)"), l->path[i], im.width, im.height, w, h);
                ok = false;
            }
            if (ok) {
                const uint32_t* tex = im.raw ? im.raw : im.texels;
                for (int y = 0; y < h; y++) // the image keeps its bottom row first, the movie wants the top one
                    memcpy(rgba + (size_t)y * w * 4, tex + (size_t)(h - 1 - y) * w, (size_t)w * 4);
                ok = video_write_frame(v, rgba, err, sizeof err);
                if (ok) st->video_frames++;
            }
        }
        image_data_free(&im);
    }
    char cerr[300] = "";
    if (v && !video_close(v, cerr, sizeof cerr)) {
        if (ok) snprintf(err, sizeof err, "%s", cerr);
        ok = false;
    }
    free(rgba);
    if (!ok) {
        say(TR("vídeo: %s"), err);
        st->failed++;
        return CLI_FAILED;
    }
    say(TR("vídeo: %d quadros, %d x %d -> %s"), st->video_frames, w, h, path);
    return CLI_OK;
}

int cli_render_job(const CliJob* j, const char* done_path, unsigned key, CliStats* st) {
    CliStats local;
    if (!st) {
        memset(&local, 0, sizeof local);
        st = &local;
    }
    Scene* s = calloc(1, sizeof *s);
    char err[400] = "";
    if (!s || !scene_load_file(s, NULL, j->scene, err, sizeof err)) {
        say(TR("Erro ao abrir %s: %s"), j->scene, s ? err : "");
        free(s);
        st->failed++;
        return CLI_FAILED;
    }
    if (j->scene_name[0]) { // --scene: another scene of the file (scene_set.h)
        int k = scene_set_find(s->scenes, j->scene_name);
        if (k < 0 && strcmp(j->scene_name, scene_set_active_name(s)) != 0) {
            say(TR("--scene: o arquivo não tem a cena \"%s\""), j->scene_name);
            scene_clear(s);
            free(s);
            st->failed++;
            return CLI_FAILED;
        }
        if (k >= 0 && k != s->scenes->active) {
            scene_set_switch(s, k);
            anim_evaluate_scene(s, (float)s->frame_current);
            scene_update_world(s);
            scene_evaluate(s, -1);
        }
    }
    if (j->view_layer[0]) { // --view-layer: its collections, as the render of that layer
        const ViewLayers* vl = s->view_layers;
        int k = -1;
        for (int i = 0; vl && i < vl->count && k < 0; i++)
            if (strcmp(vl->layers[i].name, j->view_layer) == 0) k = i;
        if (k < 0 && strcmp(j->view_layer, "ViewLayer") != 0) {
            say(TR("--view-layer: a cena não tem a camada \"%s\""), j->view_layer);
            scene_clear(s);
            free(s);
            st->failed++;
            return CLI_FAILED;
        }
        if (k >= 0) view_layer_set_active(s, k);
    }
    scene_file(j->scene); // a bake next to the scene is shown instead of simulating
    if (j->output[0]) snprintf(s->render.out.filepath, sizeof s->render.out.filepath, "%s", j->output);
    if (j->samples > 0) s->render.samples = j->samples;
    if (j->percent > 0) s->render.res_percent = j->percent;
    int result = CLI_OK;
    if (imf_is_video(s->render.out.file_format)) {
        say("%s", TR("A saída da cena é um vídeo: pela linha de comando só saem imagens por quadro. Troque o formato em Saída."));
        result = CLI_FAILED;
        st->failed++;
    }
    if (s->render.denoise) say("%s", TR("Aviso: o Denoiser da cena não é aplicado pela linha de comando."));
    int f0 = j->anim ? s->frame_start : j->frames_given ? j->frame_start : s->frame_current;
    int f1 = j->anim ? s->frame_end : j->frames_given ? j->frame_end : s->frame_current;
    bool overwrite = j->overwrite < 0 ? s->render.out.use_overwrite : j->overwrite != 0;
    char dir[1100];
    folder_of(j->scene, dir, sizeof dir);
    ColorView view = render_color_view(&s->render);
    FrameList list = { 0 };
    FrameList* frames = j->video[0] ? &list : NULL;
    TakeBase* base_state = s->takes && s->takes->count ? takes_base_capture(s) : NULL; // I37: what the takes change, to put back
    char out_base[TL_OUTPUT_PATH_LEN];
    snprintf(out_base, sizeof out_base, "%s", s->render.out.filepath);
    if (j->take[0] && result == CLI_OK) {
        int ti = take_find(s, j->take);
        int miss = 0;
        if (ti < 0 || !take_apply(s, ti, &miss)) {
            say(TR("--take: a cena não tem o take \"%s\""), j->take);
            st->failed++;
            result = CLI_FAILED;
        } else if (miss) say(TR("take %s: %d objeto(s) ou material(is) não encontrados (ignorados)"), j->take, miss);
        if (j->samples > 0) s->render.samples = j->samples; // the command line's still win
        if (j->percent > 0) s->render.res_percent = j->percent;
    }
    if (j->takes && result == CLI_OK) {
        const TakeList* tl = s->takes;
        if (!tl || !tl->count) {
            say("%s", TR("--takes: a cena não tem takes"));
            st->failed++;
            result = CLI_FAILED;
        }
        char tbase[TL_OUTPUT_PATH_LEN];
        snprintf(tbase, sizeof tbase, "%s", out_base);
        char* ta = strrchr(tbase, '\\');
        char* tb = strrchr(tbase, '/');
        char* tcut = ta > tb ? ta : tb;
        if (tcut) tcut[1] = '\0';
        else tbase[0] = '\0';
        for (int i = 0; tl && i < tl->count && result == CLI_OK; i++) {
            const Take* tk = &tl->takes[i];
            if (!tk->enabled) continue;
            takes_base_restore(s, base_state);
            int miss = 0;
            take_apply(s, i, &miss);
            if (j->samples > 0) s->render.samples = j->samples;
            if (j->percent > 0) s->render.res_percent = j->percent;
            char fname[TL_TAKE_NAME_LEN];
            take_file_name(tk, fname, sizeof fname);
            snprintf(s->render.out.filepath, sizeof s->render.out.filepath, "%s%s/%s_####", tbase, fname, fname);
            unsigned tkey = key ^ (line_key(tk->name) * 40503u + 977u);
            int cam = takes_camera(s);
            say(TR("take %s: quadros %d a %d, câmera %s%s"), tk->name, f0, f1, cam >= 0 ? s->objects[cam].name : TR("(a da cena)"), miss ? TR(" (há objetos ou materiais não encontrados)") : "");
            int before = st->failed;
            for (int f = f0; f <= f1 && result == CLI_OK; f++) result = render_one(s, j, f, dir, &view, overwrite, done_path, tkey, st, frames);
            if (result == CLI_OK && st->failed == before) st->takes++;
        }
    } else if (j->shots && result == CLI_OK) {
        // P4: the cut list, a shot at a time. Each shot's frames go into <output folder>/<shot>/<shot>_#### and have
        // their own key in the queue's record, so the queue continues inside the shot where it stopped.
        const ShotList* l = s->shots;
        if (!l || !l->count) {
            say("%s", TR("--shots: a cena não tem shots"));
            st->failed++;
            result = CLI_FAILED;
        }
        char base[TL_OUTPUT_PATH_LEN];
        snprintf(base, sizeof base, "%s", out_base);
        char* a = strrchr(base, '\\');
        char* b = strrchr(base, '/');
        char* cut = a > b ? a : b;
        if (cut) cut[1] = '\0';
        else base[0] = '\0';
        for (int i = 0; l && i < l->count && result == CLI_OK; i++) {
            const Shot* sh = &l->shots[i];
            if (!sh->enabled) continue;
            char fname[TL_SHOT_NAME_LEN];
            shot_file_name(sh, fname, sizeof fname);
            snprintf(s->render.out.filepath, sizeof s->render.out.filepath, "%s%s/%s_####", base, fname, fname);
            unsigned skey = key ^ (line_key(sh->name) * 2654435761u);
            if (base_state && !j->take[0]) { // the shot's own take over the scene as it was loaded
                takes_base_restore(s, base_state);
                int ti = sh->take[0] ? take_find(s, sh->take) : -1;
                if (ti >= 0) take_apply(s, ti, NULL);
                else if (sh->take[0]) say(TR("shot %s: a cena não tem o take \"%s\" (renderizado sem take)"), sh->name, sh->take);
                if (j->samples > 0) s->render.samples = j->samples;
                if (j->percent > 0) s->render.res_percent = j->percent;
            }
            int cam = shots_camera_at(s, sh->start);
            say(TR("shot %s: quadros %d a %d, câmera %s"), sh->name, sh->start, sh->end, cam >= 0 ? s->objects[cam].name : TR("(a da cena)"));
            int before = st->failed;
            for (int f = sh->start; f <= sh->end && result == CLI_OK; f++) result = render_one(s, j, f, dir, &view, overwrite, done_path, skey, st, frames);
            if (result == CLI_OK && st->failed == before) st->shots++;
        }
    } else {
        for (int f = f0; f <= f1 && result == CLI_OK; f++) result = render_one(s, j, f, dir, &view, overwrite, done_path, key, st, frames);
    }
    if (result == CLI_OK && j->video[0]) result = write_video(s, j->video, dir, &list, st);
    free(list.path);
    takes_base_free(base_state);
    scene_clear(s);
    free(s);
    scene_file("");
    return result;
}

// --- --bake: the simulations' bakes, each frame into its .tlsim ----------------------------------------------------------

int cli_bake_job(const CliJob* j, CliStats* st) {
    CliStats local;
    if (!st) {
        memset(&local, 0, sizeof local);
        st = &local;
    }
    Scene* s = calloc(1, sizeof *s);
    char err[400] = "";
    if (!s || !scene_load_file(s, NULL, j->scene, err, sizeof err)) {
        say(TR("Erro ao abrir %s: %s"), j->scene, s ? err : "");
        free(s);
        st->failed++;
        return CLI_FAILED;
    }
    scene_file(j->scene); // the bakes go next to the scene, where the program looks for them when it opens it
    sim_set_deferred(false);
    sim_eval_frame(s, s->frame_current); // the runtimes; a whole bake already on disk is found here
    int result = CLI_OK;
    if (j->bake_free) { // --free: the bakes (and what was left of interrupted ones) go
        int n = 0;
        for (int k = 0; k < sim_type_count(); k++) {
            const SimType* t = sim_type_at(k);
            if (!t->count || !t->instance || !t->free_bake || (j->sim[0] && strcmp(j->sim, t->id))) continue;
            for (int i = 0; i < t->count(s); i++) {
                char nm[128] = "";
                t->instance(s, i, nm, sizeof nm, NULL);
                if (j->name[0] && strcmp(j->name, nm)) continue;
                t->free_bake(s, i);
                say(TR("bake liberado: %s, %s"), t->id, nm);
                n++;
            }
        }
        if (!n) say("%s", TR("nenhuma simulação com esse tipo ou nome"));
        if (!n && (j->sim[0] || j->name[0])) result = CLI_FAILED, st->failed++;
    } else {
        // The types that write a .tlsim; one that still bakes in its own way only when it is asked for by --sim
        sim_queue_clear();
        int added = 0, left = 0;
        char left_ids[200] = "";
        for (int k = 0; k < sim_type_count(); k++) {
            const SimType* t = sim_type_at(k);
            if (!t->count || !t->instance || (!t->bake && !sim_type_stepped(t))) continue;
            if (j->sim[0] && strcmp(j->sim, t->id)) continue;
            int n = t->count(s);
            if (!n) continue;
            if (!sim_type_stepped(t) && !j->sim[0]) {
                left += n;
                if (strlen(left_ids) + strlen(t->id) + 3 < sizeof left_ids) {
                    if (left_ids[0]) strcat(left_ids, ", ");
                    strcat(left_ids, t->id);
                }
                continue;
            }
            added += sim_queue_add(s, t->id, j->name[0] ? j->name : NULL);
        }
        if (left) say(TR("%d simulação(ões) de tipos que ainda não gravam .tlsim ficaram de fora (%s): peça com --sim TIPO"), left, left_ids);
        if (!added) {
            say("%s", j->sim[0] || j->name[0] ? TR("nenhuma simulação com esse tipo ou nome") : TR("a cena não tem simulação para o bake"));
            if (j->sim[0] || j->name[0]) result = CLI_FAILED, st->failed++;
        }
        int shown = -1, counted = 0, ended = 0; // the item being reported, its next frame, the items already closed
        double t0 = tl_time_seconds();
        for (;;) {
            if (g_stop_after == 0 && sim_queue_active()) { // the interruption asked for (a test, TLENDER_CLI_STOP_AFTER)
                sim_queue_stop();
                st->stopped = true;
                result = CLI_STOPPED;
                break;
            }
            bool more = sim_queue_tick(s, 0.0, false);
            for (int i = ended; i < sim_queue_count(); i++) { // the items this step started, ran or ended
                const SimBakeItem* it = sim_queue_item(i);
                if (it->state == SIM_BAKE_WAITING) break;
                if (i != shown) {
                    shown = i;
                    counted = it->start + 1 + it->resumed; // the first frame this run simulates
                    t0 = tl_time_seconds();
                    if (it->stepped && it->state != SIM_BAKE_FAILED) {
                        say(TR("bake %d: %s, %s: quadros %d a %d, %d já feito(s)"), i + 1, it->type, it->name, it->start, it->end, it->resumed);
                        st->resumed += it->resumed;
                    } else if (it->state != SIM_BAKE_FAILED) say(TR("bake %d: %s, %s (no formato próprio da simulação)"), i + 1, it->type, it->name);
                }
                if (it->stepped && it->next > counted) {
                    int n = it->next - counted;
                    st->baked += n;
                    if (g_stop_after > 0) g_stop_after = g_stop_after > n ? g_stop_after - n : 0;
                    counted = it->next;
                    say(TR("  quadro %d de %d"), it->next - 1, it->end);
                }
                if (it->state == SIM_BAKE_DONE) {
                    st->bakes_done++;
                    say(TR("bake %d pronto em %.2f s"), i + 1, tl_time_seconds() - t0);
                } else if (it->state == SIM_BAKE_FAILED) {
                    st->failed++;
                    result = CLI_FAILED;
                    say(TR("bake %d: %s, %s: falhou: %s"), i + 1, it->type, it->name, TR(it->msg));
                }
                if (it->state == SIM_BAKE_RUNNING) break;
                ended = i + 1;
            }
            if (!more) break;
        }
        sim_queue_clear();
    }
    scene_clear(s);
    free(s);
    scene_file("");
    return result;
}

int cli_queue_run(const char* queue_path, CliStats* st) {
    CliStats local;
    if (!st) {
        memset(&local, 0, sizeof local);
        st = &local;
    }
    FILE* f = tl_fopen(queue_path, "r");
    if (!f) {
        say(TR("Não foi possível abrir a fila: %s"), queue_path);
        return CLI_FAILED;
    }
    char done[1200];
    snprintf(done, sizeof done, "%s.feito", queue_path);
    char line[4096];
    int result = CLI_OK, n = 0;
    bool first = true;
    while (result != CLI_STOPPED && fgets(line, sizeof line, f)) {
        if (first && !memcmp(line, "\xEF\xBB\xBF", 3)) memmove(line, line + 3, strlen(line + 3) + 1); // a file saved with a BOM (Notepad)
        first = false;
        unsigned key = line_key(line);
        char* argv[64];
        int argc = cli_split_line(line, argv, 64);
        if (argc == 0) continue; // empty or a comment
        n++;
        CliJob j;
        char err[300];
        if (!cli_job_parse(argc, argv, &j, err, sizeof err)) {
            say(TR("fila, linha %d: %s"), n, err);
            st->failed++;
            result = CLI_FAILED;
            continue; // the other lines still run
        }
        say(TR("fila, trabalho %d: %s"), n, j.scene);
        int r = j.bake ? cli_bake_job(&j, st) : cli_render_job(&j, done, key, st);
        if (r == CLI_STOPPED) result = CLI_STOPPED;
        else if (r != CLI_OK) result = CLI_FAILED;
    }
    fclose(f);
    bool bakes = st->baked || st->resumed || st->bakes_done;
    if (bakes) say(TR("fila: %d quadro(s) simulado(s), %d já feito(s), %d bake(s) pronto(s)"), st->baked, st->resumed, st->bakes_done);
    say(TR("fila: %d quadro(s) renderizado(s), %d já feito(s), %d falha(s)%s"), st->rendered, st->skipped, st->failed,
        result == CLI_STOPPED ? TR("; interrompida: rode de novo para continuar") : "");
    return result;
}

static bool ends_with_nocase(const char* s, const char* end) {
    size_t n = strlen(s), m = strlen(end);
    if (n < m) return false;
    for (size_t i = 0; i < m; i++) {
        char a = s[n - m + i], b = end[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

int cli_export(const char* scene_path, const char* out_path) {
    Scene* s = calloc(1, sizeof *s);
    char err[400] = "";
    if (!s || !scene_load_file(s, NULL, scene_path, err, sizeof err)) {
        say(TR("Erro ao abrir %s: %s"), scene_path, s ? err : "");
        free(s);
        return CLI_FAILED;
    }
    scene_file(scene_path); // a baked simulation is exported as baked
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_evaluate(s, -1);
    IoExportOptions opt;
    io_export_options_default(&opt);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    bool known = true, ok = false;
    if (ends_with_nocase(out_path, ".glb") || ends_with_nocase(out_path, ".gltf")) ok = gltf_export_file(s, out_path, &opt, &rep, err, sizeof err);
    else if (ends_with_nocase(out_path, ".fbx")) ok = fbx_export_file(s, out_path, &opt, &rep, err, sizeof err);
    else if (ends_with_nocase(out_path, ".obj")) {
        opt.animation = false; // one file, the current frame (with animation OBJ writes a file per frame)
        ok = obj_export_file(s, out_path, &opt, &rep, err, sizeof err);
    }
    else if (ends_with_nocase(out_path, ".ply")) ok = ply_export_file(s, out_path, &opt, &rep, err, sizeof err);
    else if (ends_with_nocase(out_path, ".stl")) ok = stl_export_file(s, out_path, &opt, &rep, err, sizeof err);
    else if (ends_with_nocase(out_path, ".usd") || ends_with_nocase(out_path, ".usda") || ends_with_nocase(out_path, ".usdc"))
        ok = usd_export_file(s, out_path, &opt, &rep, err, sizeof err);
    else if (ends_with_nocase(out_path, ".abc")) ok = abc_export_file(s, out_path, &opt, &rep, err, sizeof err);
    else known = false;
    scene_clear(s);
    free(s);
    scene_file("");
    if (!known) {
        say(TR("Formato de exportação desconhecido: %s (.glb .gltf .fbx .obj .ply .stl .usd .usda .usdc .abc)"), out_path);
        return CLI_USAGE;
    }
    if (ok) say(TR("exportado: %s"), out_path);
    else say(TR("Erro ao exportar %s: %s"), out_path, err);
    return ok ? CLI_OK : CLI_FAILED;
}

int cli_python(const char* script_path, const char* scene_path) {
    Scene* s = calloc(1, sizeof *s);
    char err[400] = "";
    if (!s) return CLI_FAILED;
    if (scene_path) {
        if (!scene_load_file(s, NULL, scene_path, err, sizeof err)) {
            say(TR("Erro ao abrir %s: %s"), scene_path, err);
            free(s);
            return CLI_FAILED;
        }
        scene_file(scene_path);
    } else scene_init_default(s);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_evaluate(s, -1);
    OpContext c;
    memset(&c, 0, sizeof c);
    c.scene = s;
    ScriptResult r;
    memset(&r, 0, sizeof r);
    bool ok = script_run_file(&c, script_path, &r) && r.ok;
    if (r.output && r.output[0]) { // whole, however long
        fputs(r.output, stdout);
        fflush(stdout);
        if (g_log) fputs(r.output, g_log);
    }
    if (!ok && r.error[0]) say("%s", r.error);
    script_result_free(&r);
    scene_clear(s);
    free(s);
    if (scene_path) scene_file("");
    return ok ? CLI_OK : CLI_FAILED;
}

static void usage(void) {
    say("%s", TR("Tlender sem janela:"));
    say("  tlender.exe --render cena.tlend [--frame N | --frames A-B | --anim] [--output caminho] [--samples N] [--percent P]");
    say("              [--device cpu|gpu] [--overwrite | --keep] [--log arquivo]");
    say("  tlender.exe --bake cena.tlend [--sim TIPO] [--name \"Objeto > Modificador\"] [--free] [--log arquivo]");
    say("              %s", TR("(o bake das simulações, cada quadro no .tlsim; interrompido, continua de onde parou)"));
    say("  tlender.exe --queue fila.txt [--log arquivo]      %s", TR("(uma linha de opções por trabalho; continua de onde parou)"));
    say("  tlender.exe --export cena.tlend saida.glb         (.glb .gltf .fbx .obj .ply .stl .usd .usda .usdc .abc)");
    say("  tlender.exe --render cena.tlend --anim --video saida.mp4   (.mp4 .avi) %s", TR("(junta os quadros num vídeo)"));
    say("  tlender.exe --python script.py [cena.tlend]       %s", TR("(roda um script Python sem janela)"));
    say("  tlender.exe --api-reference pasta                 %s", TR("(tlender_api.md e tlender_api.json: a referência para IA)"));
}

int cli_main(int argc, char** argv) {
    const char* queue = NULL;
    const char* export_scene = NULL;
    const char* export_out = NULL;
    const char* api_dir = NULL;
    const char* python = NULL;
    const char* python_scene = NULL;
    bool help = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--log") && i + 1 < argc) g_log = tl_fopen(argv[++i], "a");
        else if (!strcmp(argv[i], "--queue") && i + 1 < argc) queue = argv[++i];
        else if (!strcmp(argv[i], "--export") && i + 2 < argc) {
            export_scene = argv[i + 1];
            export_out = argv[i + 2];
            i += 2;
        } else if (!strcmp(argv[i], "--api-reference") && i + 1 < argc) api_dir = argv[++i];
        else if (!strcmp(argv[i], "--python") && i + 1 < argc) {
            python = argv[++i];
            if (i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0) python_scene = argv[++i];
        }
        else if (!strcmp(argv[i], "--help")) help = true;
    }
    const char* stop = getenv("TLENDER_CLI_STOP_AFTER");
    if (stop && stop[0]) g_stop_after = atoi(stop);
    int result;
    CliStats st;
    memset(&st, 0, sizeof st);
    if (help) {
        usage();
        result = CLI_OK;
    } else if (api_dir) { // the reference for an AI, generated from this program (api_ref.h)
        char err[300] = "";
        bool ok = api_ref_write_files(api_dir, err, sizeof err);
        if (ok) say(TR("Referência gravada em %s"), api_dir);
        else say(TR("Não gravou: %s"), err);
        result = ok ? CLI_OK : CLI_FAILED;
    } else if (python) result = cli_python(python, python_scene);
    else if (export_scene) result = cli_export(export_scene, export_out);
    else if (queue) result = cli_queue_run(queue, &st);
    else {
        CliJob j;
        char err[300];
        if (!cli_job_parse(argc - 1, argv + 1, &j, err, sizeof err)) {
            say("%s", err);
            usage();
            result = CLI_USAGE;
        } else if (j.bake) {
            result = cli_bake_job(&j, &st);
            if (!j.bake_free)
                say(TR("%d quadro(s) simulado(s), %d já feito(s), %d bake(s) pronto(s), %d falha(s)%s"), st.baked, st.resumed, st.bakes_done, st.failed,
                    result == CLI_STOPPED ? TR("; interrompido: rode de novo para continuar") : "");
        } else {
            result = cli_render_job(&j, NULL, 0, &st);
            say(TR("%d quadro(s) renderizado(s), %d já feito(s), %d falha(s)%s"), st.rendered, st.skipped, st.failed,
                result == CLI_STOPPED ? TR("; interrompido: rode de novo para continuar") : "");
        }
    }
    cli_shutdown();
    return result;
}
