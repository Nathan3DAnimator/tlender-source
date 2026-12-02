// render_image (mcp_render.h).
#include "mcp_render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "denoise.h"
#include "mcp_anim.h"
#include "mcp_tool_util.h"
#include "platform.h"
#include "render.h"
#include "scene.h"
#include "texpaint.h"
#include "undo_guard.h"

// Bytes per pixel of a render in progress (the job's sums and guides, adaptive sampling, the 8-bit picture), and what the
// denoiser adds (the guides read back, its job's copies and the filter's own memory).
#define BYTES_PER_PIXEL 72
#define BYTES_PER_PIXEL_DENOISE 200

typedef struct RenderState {
    RenderJob* job;      // owned here until its picture is read
    DenoiseJob* denoise; // owned here until finished
    float* color;        // the noisy picture, kept for when the denoiser fails
    uint8_t* rgba;
    ColorView view;      // of the rendered frame
    int w, h, full_w, full_h, region[4], frame, samples_done, prefilter;
    bool windowed, want_denoise, late;
    double t0, seconds, limit, prepare_ms, finish_ms;
    char camera[TL_NAME_LEN];
} RenderState;

static void render_drop(McpCall* c) {
    RenderState* st = c->state;
    if (!st) return;
    if (st->job) {
        render_cancel(st->job);
        render_free(st->job);
    }
    if (st->denoise) denoise_job_finish(st->denoise, NULL, NULL, 0);
    free(st->color);
    free(st->rgba);
    free(st);
    c->state = NULL;
}

static bool whole(const JsonValue* v, double lo, double hi) {
    return v && v->type == JSON_NUMBER && v->num >= lo && v->num <= hi && v->num == floor(v->num);
}

// A number argument in lo..hi (a whole one when `integer`); `def` when absent. False after mcp_fail.
static bool in_range(McpCall* c, const char* key, double def, double lo, double hi, bool integer, double* out) {
    const JsonValue* v = mcp_arg(c, key);
    *out = def;
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(v->num >= lo && v->num <= hi) || (integer && v->num != floor(v->num))) {
        mcp_fail(c, "\"%s\" must be %s from %g to %g", key, integer ? "a whole number" : "a number", lo, hi);
        return false;
    }
    *out = v->num;
    return true;
}

typedef struct RenderAsk {
    int camera;          // object index, -1: the render's own
    int res_x, res_y;    // the full image before the percentage
    int percent, samples, frame, max_size;
    int region[4];
    bool has_frame, has_region, denoise;
    double limit;
} RenderAsk;

static bool render_ask(McpCall* c, const Scene* s, RenderAsk* a) {
    memset(a, 0, sizeof *a);
    a->camera = -1;
    a->res_x = s->render.res_x;
    a->res_y = s->render.res_y;
    const JsonValue* res = mcp_arg(c, "resolution");
    if (res) {
        if (res->type != JSON_ARRAY || res->count != 2 || !whole(&res->items[0], 4, MCP_RENDER_MAX_SIDE) ||
            !whole(&res->items[1], 4, MCP_RENDER_MAX_SIDE)) {
            mcp_fail(c, "\"resolution\" is [width, height], whole numbers from 4 to %d", MCP_RENDER_MAX_SIDE);
            return false;
        }
        a->res_x = (int)res->items[0].num;
        a->res_y = (int)res->items[1].num;
    }
    double percent, samples, limit, frame, max_size;
    if (!in_range(c, "percent", res ? 100 : 50, 1, 400, true, &percent) || !in_range(c, "samples", 16, 1, 4096, true, &samples) ||
        !in_range(c, "time_limit", 120, 1, 1800, false, &limit) || !in_range(c, "frame", s->frame_current, 0, 1048574, true, &frame) ||
        !in_range(c, "max_size", 0, 64, MCP_RENDER_PICTURE_MAX, true, &max_size))
        return false;
    a->percent = (int)percent;
    a->samples = (int)samples;
    a->limit = limit;
    a->frame = (int)frame;
    a->has_frame = mcp_arg(c, "frame") != NULL;
    a->denoise = mcp_arg_bool(c, "denoise", false);
    long long full_w = (long long)a->res_x * a->percent / 100, full_h = (long long)a->res_y * a->percent / 100;
    if (full_w < 1 || full_h < 1 || full_w > MCP_RENDER_MAX_SIDE || full_h > MCP_RENDER_MAX_SIDE) {
        mcp_fail(c, "the image would be %lld x %lld: each side from 1 to %d (change \"resolution\" or \"percent\")", full_w, full_h,
                 MCP_RENDER_MAX_SIDE);
        return false;
    }
    long long w = full_w, h = full_h;
    const JsonValue* region = mcp_arg(c, "region");
    if (region) {
        bool ok = region->type == JSON_ARRAY && region->count == 4 && whole(&region->items[0], 0, full_w - 1) &&
                  whole(&region->items[1], 0, full_h - 1) && whole(&region->items[2], 8, MCP_RENDER_PICTURE_MAX) &&
                  whole(&region->items[3], 8, MCP_RENDER_PICTURE_MAX);
        for (int k = 0; ok && k < 4; k++) a->region[k] = (int)region->items[k].num;
        if (!ok || a->region[0] + (long long)a->region[2] > full_w || a->region[1] + (long long)a->region[3] > full_h) {
            mcp_fail(c, "\"region\" is [x, y, width, height] inside the %lld x %lld image (y from the top; sides 8 to %d)", full_w, full_h,
                     MCP_RENDER_PICTURE_MAX);
            return false;
        }
        a->has_region = true;
        w = a->region[2];
        h = a->region[3];
    }
    long long pixels = w * h, cap = a->denoise ? MCP_RENDER_MAX_PIXELS_DENOISE : MCP_RENDER_MAX_PIXELS;
    if (pixels > cap) {
        mcp_fail(c, "%lld x %lld is %.1f MP; one call renders at most %.1f MP%s: render it in parts with \"region\", or lower "
                    "\"percent\"%s",
                 w, h, (double)pixels * 1e-6, (double)cap * 1e-6, a->denoise ? " with \"denoise\"" : "", a->denoise ? " (or without denoise)" : "");
        return false;
    }
    uint64_t need = (uint64_t)pixels * (BYTES_PER_PIXEL + (a->denoise ? BYTES_PER_PIXEL_DENOISE : 0)), ram = undo_physical_ram();
    if (ram && need > ram / 4) {
        mcp_fail(c, "this render needs about %llu MB of pixel buffers, over a quarter of the machine's memory: use a smaller "
                    "\"region\" or \"percent\"",
                 (unsigned long long)(need >> 20));
        return false;
    }
    a->max_size = max_size > 0 ? (int)max_size : a->has_region ? (int)(w > h ? w : h) : 768;
    if (!max_size && a->max_size > 2048) a->max_size = 2048;
    if (a->max_size < 64) a->max_size = 64;
    if (mcp_arg(c, "camera")) {
        const char* name = mcp_arg_str(c, "camera", "");
        int i = mcp_find_object(s, name);
        if (i < 0 || s->objects[i].type != OBJ_CAMERA) {
            mcp_fail(c, "\"camera\": there is no camera object named \"%s\" (list_objects with type CAMERA)", name);
            return false;
        }
        a->camera = i;
    }
    return true;
}

// The first call: the scene at the asked frame, copied into a job, and given back as it was before returning.
static int render_begin(McpCall* c) {
    Scene* s = c->host->scene;
    RenderAsk a;
    if (!render_ask(c, s, &a)) return MCP_DONE;
    RenderState* st = calloc(1, sizeof *st);
    if (!st) return mcp_fail(c, "out of memory");
    double t0 = tl_time_seconds();
    int frame_was = s->frame_current;
    McpPoseSave pose;
    memset(&pose, 0, sizeof pose);
    bool moved = a.has_frame && a.frame != frame_was;
    if (moved) {
        if (!mcp_pose_save(s, &pose)) {
            mcp_pose_free(&pose);
            free(st);
            return mcp_fail(c, "out of memory keeping the pose");
        }
        s->frame_current = a.frame; // shots and camera markers choose the camera by it
        anim_evaluate_scene(s, (float)a.frame);
        scene_evaluate(s, -1);
    }
    scene_update_world(s);
    int cam = a.camera >= 0 ? a.camera : render_find_camera(s);
    if (cam >= 0) snprintf(st->camera, sizeof st->camera, "%s", s->objects[cam].name);
    st->view = render_color_view(&s->render);
    st->prefilter = s->render.denoise_prefilter;
    RenderSettings* r = &s->render;
    int keep_x = r->res_x, keep_y = r->res_y, keep_p = r->res_percent, keep_s = r->samples;
    r->res_x = a.res_x;
    r->res_y = a.res_y;
    r->res_percent = a.percent;
    r->samples = a.samples;
    st->full_w = (int)((long long)a.res_x * a.percent / 100);
    st->full_h = (int)((long long)a.res_y * a.percent / 100);
    texpaint_images_refresh(s); // the painted textures as they are now
    render_next_build_view(cam, a.has_region ? a.region : NULL);
    char err[240] = "";
    int threads = tl_cpu_count() > 2 ? tl_cpu_count() - 1 : 1; // the window keeps a core
    st->job = render_start(s, threads, err, sizeof err);
    r->res_x = keep_x;
    r->res_y = keep_y;
    r->res_percent = keep_p;
    r->samples = keep_s;
    if (moved) { // as render_view's pose_end
        s->frame_current = frame_was;
        anim_evaluate_scene(s, (float)frame_was);
        mcp_pose_restore(s, &pose);
        scene_update_world(s);
        scene_evaluate(s, -1);
    }
    mcp_pose_free(&pose);
    if (!st->job) {
        free(st);
        return mcp_fail(c, "the render did not start: %s", err);
    }
    st->frame = a.frame;
    st->windowed = a.has_region;
    memcpy(st->region, a.region, sizeof st->region);
    st->want_denoise = a.denoise;
    st->limit = a.limit;
    st->t0 = tl_time_seconds();
    st->prepare_ms = (st->t0 - t0) * 1000.0;
    c->state = st;
    return MCP_PENDING;
}

// The samples are done (or out of time): the picture, with the denoiser's job started when asked. False without memory.
static bool render_collect(RenderState* st, const RenderStatus* rs) {
    st->w = rs->width;
    st->h = rs->height;
    st->samples_done = rs->samples_done;
    double t0 = tl_time_seconds();
    st->seconds = t0 - st->t0;
    size_t n = (size_t)st->w * st->h;
    st->rgba = malloc(n * 4);
    if (!st->rgba) return false;
    render_resolve(st->job, &st->view, st->rgba);
    if (st->want_denoise) {
        st->color = malloc(n * 3 * sizeof(float));
        float* albedo = malloc(n * 3 * sizeof(float));
        float* normal = malloc(n * 3 * sizeof(float));
        if (st->color && albedo && normal) render_read(st->job, st->color, albedo, normal);
        render_free(st->job); // its buffers go before the denoiser takes its own
        st->job = NULL;
        if (st->color && albedo && normal) st->denoise = denoise_job_start_ex(st->color, albedo, normal, st->w, st->h, st->prefilter);
        free(albedo);
        free(normal);
    } else {
        render_free(st->job);
        st->job = NULL;
    }
    st->finish_ms = (tl_time_seconds() - t0) * 1000.0;
    return true;
}

static int render_answer(McpCall* c, RenderState* st) {
    double t0 = tl_time_seconds();
    char denoised[300] = "";
    if (st->want_denoise) {
        char err[200] = "not available in this version, or no memory for it";
        float* clean = malloc((size_t)st->w * st->h * 3 * sizeof(float));
        bool ok = false;
        if (st->denoise) ok = denoise_job_finish(st->denoise, clean, err, sizeof err) && clean;
        st->denoise = NULL;
        if (ok) {
            render_tonemap_view(clean, st->w, st->h, &st->view, st->rgba, st->w, false);
            for (size_t i = 0, n = (size_t)st->w * st->h; i < n; i++) st->rgba[4 * i + 3] = 255;
            snprintf(denoised, sizeof denoised, "denoised (Open Image Denoise, %s); ", denoise_device_name());
        } else snprintf(denoised, sizeof denoised, "denoise failed (the noisy picture): %s; ", err);
        free(clean);
    }
    const char* path = mcp_arg_str(c, "path", NULL);
    if (path && path[0]) {
        if (png_write_rgba(path, st->rgba, st->w, st->h)) mcp_printf(c, "saved %s; ", path);
        else mcp_printf(c, "could not save %s; ", path);
    }
    mcp_printf(c, "camera \"%s\", frame %d, %d x %d", st->camera, st->frame, st->full_w, st->full_h);
    if (st->windowed)
        mcp_printf(c, ", region [%d,%d,%d,%d]", st->region[0], st->region[1], st->region[2], st->region[3]);
    mcp_printf(c, "; %d samples in %.1f s%s; %s", st->samples_done, st->seconds, st->late ? " (time limit: partial)" : "", denoised);
    int max = (int)mcp_arg_num(c, "max_size", 0);
    if (max <= 0) {
        max = st->windowed ? (st->w > st->h ? st->w : st->h) : 768;
        if (max > 2048) max = 2048;
        if (max < 64) max = 64;
    }
    int ow = 0, oh = 0;
    bool ok = mcp_png(c, st->rgba, st->w, st->h, max, &ow, &oh);
    if (ok)
        mcp_printf(c, "the window blocked %.0f ms to prepare the scene and %.0f ms to finish; {\"width\":%d,\"height\":%d}", st->prepare_ms,
                   st->finish_ms + (tl_time_seconds() - t0) * 1000.0, ow, oh);
    render_drop(c);
    return ok ? MCP_DONE : mcp_fail(c, "the picture could not be encoded");
}

int mcp_t_render_image(McpCall* c) {
    if (c->frames < 0) { // cancelled (a denoiser still filtering is waited for)
        render_drop(c);
        return MCP_DONE;
    }
    RenderState* st = c->state;
    if (!st) return render_begin(c);
    if (st->job) {
        RenderStatus rs;
        render_get_status(st->job, &rs);
        st->late = tl_time_seconds() - st->t0 > st->limit;
        // out of time: still one pass over the whole picture
        if (!rs.finished && !(st->late && rs.samples_done >= 1)) return MCP_PENDING;
        if (rs.finished) st->late = false;
        else render_cancel(st->job);
        if (!render_collect(st, &rs)) {
            render_drop(c);
            return mcp_fail(c, "out of memory reading the render: use a smaller \"region\" or \"percent\"");
        }
    }
    if (st->denoise && !denoise_job_done(st->denoise)) return MCP_PENDING;
    return render_answer(c, st);
}
