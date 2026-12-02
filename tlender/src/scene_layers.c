// The layers of the embedded scenes in a final render (scene_embed.h: Background under the scene, Overlay over it):
// each one is the embedded scene rendered by the live scene's engine and device through the live scene's camera moved
// into its space, with its own World and lights, then composited with the live scene's image. Shared by the app
// (F12, animations), the command line and the tests, so the three engines and both devices do the same.
#include "scene_layers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu_render.h"
#include "i18n.h"
#include "platform.h"
#include "render.h"
#include "rt_engine.h"
#include "scene.h"
#include "scene_embed.h"

bool scene_layers_wanted_alpha(const Scene* a) {
    int idx[TL_MAX_EMBEDS];
    int n = scene_embed_layers(a, idx, TL_MAX_EMBEDS);
    for (int i = 0; i < n; i++)
        if (a->embeds->items[idx[i]].mode == EMBED_BACKGROUND) return true;
    return false;
}

bool scene_render_rgba(Scene* s, const RenderCamera* cam, struct GpuDevice* d, int samples, float* rgba, char* err,
                       size_t err_cap) {
    int w = cam->width, h = cam->height;
    size_t px = (size_t)w * (size_t)h;
    float* rgb = malloc(px * 12);
    float* alpha = malloc(px * 4);
    if (!rgb || !alpha) {
        free(rgb);
        free(alpha);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    for (size_t i = 0; i < px; i++) alpha[i] = 1.0f;
    bool ok = false;
    RenderStatus st;
    memset(&st, 0, sizeof st);
    if (s->render.engine == RENDER_ENGINE_REALTIME) {
        if (d) {
            rt_device_warm(d);
            while (rt_device_compiling(d)) tl_sleep_seconds(0.005);
            RtJob* job = rt_job_start(d, s, cam, err, err_cap);
            if (job) {
                rt_job_set_time_budget(job, s->render.rt.final_time);
                while (rt_job_step(job)) {}
                rt_job_status(job, &st);
                ok = st.width == w && st.height == h;
                if (ok) rt_job_read(job, rgb, NULL, NULL);
                if (ok) rt_job_read_alpha(job, alpha);
                rt_job_free(job);
            }
        } else {
            snprintf(err, err_cap, "%s", TR("o motor Tempo real precisa de uma GPU com ray tracing"));
        }
    } else if (d && s->render.device == RENDER_GPU) {
        GpuRenderJob* job = gpu_render_start_ex(d, s, cam, samples, err, err_cap);
        if (job) {
            gpu_render_wait(job);
            gpu_render_get_status(job, &st);
            ok = st.width == w && st.height == h;
            if (ok) gpu_render_read(job, rgb, NULL, NULL);
            if (ok) gpu_render_read_alpha(job, alpha);
            gpu_render_free(job);
        }
    } else {
        RenderJob* job = render_start_ex(s, cam, samples, 0, err, err_cap);
        if (job) {
            for (;;) {
                render_get_status(job, &st);
                if (st.finished) break;
                tl_sleep_seconds(0.002);
            }
            ok = st.width == w && st.height == h;
            if (ok) render_read(job, rgb, NULL, NULL);
            if (ok) render_read_alpha(job, alpha);
            render_free(job);
        }
    }
    if (ok)
        for (size_t i = 0; i < px; i++) {
            rgba[i * 4 + 0] = rgb[i * 3 + 0];
            rgba[i * 4 + 1] = rgb[i * 3 + 1];
            rgba[i * 4 + 2] = rgb[i * 3 + 2];
            rgba[i * 4 + 3] = alpha[i];
        }
    else if (!err[0])
        snprintf(err, err_cap, "%s", TR("A camada da cena incorporada não renderizou."));
    free(rgb);
    free(alpha);
    return ok;
}

bool scene_layer_render(Scene* a, int embed, struct GpuDevice* d, int w, int h, int samples, float* rgba, char* err,
                        size_t err_cap) {
    if (!a->embeds || embed < 0 || embed >= a->embeds->count) return false;
    Scene* b = (Scene*)scene_embed_source(a, &a->embeds->items[embed]);
    if (!b) return false;
    scene_embed_update(a); // B at the frame it shows (an embed that follows the frame)
    RenderCamera cam;
    memset(&cam, 0, sizeof cam);
    if (!scene_embed_layer_camera(a, embed, w, h, &cam)) {
        snprintf(err, err_cap, "%s", TR("A transformação da cena incorporada não tem inversa."));
        return false;
    }
    // B rendered as A renders (engine, device, samples, bounces...) with its own World
    RenderSettings keep = b->render;
    RenderSettings r = a->render;
    memcpy(r.world_color, keep.world_color, sizeof r.world_color);
    r.world_strength = keep.world_strength;
    r.world_volume = keep.world_volume;
    r.fog = keep.fog;
    // an Overlay is transparent where B shows nothing (A under it); a Background shows B's World (B's own film setting)
    r.film_transparent = a->embeds->items[embed].mode == EMBED_OVERLAY ? true : keep.film_transparent;
    b->render = r;
    bool ok = scene_render_rgba(b, &cam, d, samples, rgba, err, err_cap);
    b->render = keep;
    return ok;
}

int scene_layers_apply(Scene* a, struct GpuDevice* d, int w, int h, int samples, float* rgb, float* alpha, char* err,
                       size_t err_cap) {
    int idx[TL_MAX_EMBEDS];
    int n = scene_embed_layers(a, idx, TL_MAX_EMBEDS);
    if (!n) return 0;
    float* layer = malloc((size_t)w * (size_t)h * 16);
    if (!layer) return -1;
    int done = 0;
    // the Background layers first (each under what is there), then the Overlays (each over it), in the list's order
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            const SceneEmbed* e = &a->embeds->items[idx[i]];
            if ((pass == 0) != (e->mode == EMBED_BACKGROUND)) continue;
            if (!scene_layer_render(a, idx[i], d, w, h, samples, layer, err, err_cap)) continue;
            scene_embed_composite(e->mode, e->opacity, rgb, alpha, layer, w, h);
            done++;
        }
    free(layer);
    return done;
}
