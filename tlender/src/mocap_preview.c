// The Mocap tab's video preview in real time (mocap_preview.h).
#include "mocap_preview.h"
#include "mocap_engine.h"
#include "image.h"
#include "platform.h"
#include "platform_files.h"
#include "video_in.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mpv_init(MocapPreview* p) {
    memset(p, 0, sizeof *p);
    p->last_k = -1;
    p->ahead = 12;
    p->wait = 0.02;
}

static void stop_job(MocapPreview* p) {
    if (!p->job) return;
    mocap_job_cancel(p->job);
    mocap_job_free(p->job);
    p->job = NULL;
    if (p->partial[0]) tl_remove_file(p->partial), p->partial[0] = 0;
}

void mpv_free(MocapPreview* p) {
    stop_job(p);
    p->video[0] = p->proxy[0] = 0;
    p->proxy_ready = false;
}

static bool exists(const char* path) {
    uint64_t size = 0;
    int64_t mt;
    bool dir;
    return tl_file_stat(path, &size, &mt, &dir) && !dir && size > 0;
}

// The copy's place: the original's path, size and date make the key (a changed file gets a new copy)
static void proxy_path(const char* home, const char* video, char* out, size_t cap) {
    uint64_t size = 0;
    int64_t mt = 0;
    bool dir;
    tl_file_stat(video, &size, &mt, &dir);
    uint64_t h = 1469598103934665603ull;
    for (const char* c = video; *c; c++) {
        char ch = *c == '\\' ? '/' : *c;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        h = (h ^ (uint8_t)ch) * 1099511628211ull;
    }
    for (int i = 0; i < 8; i++) h = (h ^ ((size >> (8 * i)) & 255)) * 1099511628211ull;
    for (int i = 0; i < 8; i++) h = (h ^ (((uint64_t)mt >> (8 * i)) & 255)) * 1099511628211ull;
    const char* base = video;
    for (const char* c = video; *c; c++)
        if (*c == '/' || *c == '\\') base = c + 1;
    char stem[200];
    snprintf(stem, sizeof stem, "%s", base);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    snprintf(out, cap, "%s/cache/preview/%016llx/%s.mp4", home, (unsigned long long)h, stem);
}

void mpv_open(MocapPreview* p, const char* video, int frames, double fps, int width, int height, const char* home) {
    mpv_free(p);
    snprintf(p->video, sizeof p->video, "%s", video ? video : "");
    p->frames = frames, p->fps = fps;
    p->last_k = -1;
    const char* off = getenv("TLENDER_MOCAP_PREVIEW_PROXY");
    if (!video || !video[0] || !home || !home[0] || (off && off[0] == '0')) return;
    if (width <= 1280 && height <= 1280 && (long long)width * height <= 1280LL * 720) return; // small already
    proxy_path(home, video, p->proxy, sizeof p->proxy);
    if (exists(p->proxy)) {
        p->proxy_ready = true;
        return;
    }
    char dir[1200], ffmpeg[1100], scale[160];
    snprintf(dir, sizeof dir, "%s", p->proxy);
    char* slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    tl_make_dirs(dir);
    snprintf(p->partial, sizeof p->partial, "%s.partial.mp4", p->proxy);
    snprintf(ffmpeg, sizeof ffmpeg, "%s/tools/bin/ffmpeg.exe", home);
    if (!exists(ffmpeg)) {
        p->proxy[0] = p->partial[0] = 0;
        return;
    }
    // RGB MoCap's preview.mp4 (video.py ensure_preview): 1280x720 at most, a key frame every 12, no B frames, fast to
    // decode; here also the original's frame times kept (the tab numbers frames by the file's own times)
    snprintf(scale, sizeof scale, "scale=1280:720:force_original_aspect_ratio=decrease:force_divisible_by=2");
    const char* argv[] = { ffmpeg, "-hide_banner", "-loglevel", "error", "-nostats", "-i", video, "-map", "0:v:0", "-an", "-sn", "-dn",
                           "-vf", scale, "-c:v", "libx264", "-preset", "veryfast", "-tune", "fastdecode", "-crf", "23", "-g", "12",
                           "-keyint_min", "12", "-sc_threshold", "0", "-bf", "0", "-threads", "2", "-fps_mode", "passthrough",
                           "-pix_fmt", "yuv420p", "-y", p->partial };
    char err[256];
    p->job = mocap_engine_start_argv(argv, (int)(sizeof argv / sizeof argv[0]), dir, err, sizeof err);
    if (!p->job) p->proxy[0] = p->partial[0] = 0;
}

bool mpv_poll(MocapPreview* p) {
    if (!p->job) return false;
    int code = -1;
    if (!mocap_job_done(p->job, &code)) return false;
    mocap_job_free(p->job);
    p->job = NULL;
    if (code != 0 || !exists(p->partial) || !tl_move_path(p->partial, p->proxy)) {
        tl_remove_file(p->partial);
        p->partial[0] = p->proxy[0] = 0;
        return false;
    }
    p->partial[0] = 0;
    // the same frames as the original, or it is not used (the frame numbers would not match)
    const VideoInfo* vi = video_info(p->proxy, VIDEO_MOVIE);
    if (!vi || vi->error[0] || (p->frames > 0 && vi->frame_count != p->frames)) {
        tl_remove_file(p->proxy);
        p->proxy[0] = 0;
        return false;
    }
    p->proxy_ready = true;
    p->last_k = -1;
    return true;
}

const char* mpv_path(const MocapPreview* p) { return p->proxy_ready ? p->proxy : p->video; }

int mpv_shown(const TlImage* dst) { return dst && dst->texels && dst->anim_frame > 0 ? dst->anim_frame - 1 : -1; }

bool mpv_show(MocapPreview* p, int k, double now, TlImage* dst, bool legacy) {
    const char* path = mpv_path(p);
    if (!path[0] || k < 0) return false;
    if (p->frames > 0 && k >= p->frames) k = p->frames - 1;
    int before = dst->anim_frame, rev = dst->revision;
    if (legacy) {
        video_in_show_within(path, VIDEO_MOVIE, k + 1, 0.02, dst);
        return dst->revision != rev || dst->anim_frame != before;
    }
    // playing: the frame moved forward by a little since the last call; then the next ones are asked ahead
    int step = p->last_k >= 0 ? k - p->last_k : 0;
    bool playing = step >= 0 && step <= 4 && now - p->last_t < 0.5 && p->last_k >= 0;
    if (k != p->last_k || !playing) {
        int list[32], n = 0;
        list[n++] = k + 1;
        if (playing)
            for (int i = 1; i <= p->ahead && n < 32; i++)
                if (p->frames <= 0 || k + i < p->frames) list[n++] = k + 1 + i;
        video_in_prefetch(path, VIDEO_MOVIE, list, n); // the list replaces what was asked before (a drag's stale frames)
    }
    if (k != p->last_k) p->last_t = now;
    p->last_k = k;
    video_in_show_within(path, VIDEO_MOVIE, k + 1, p->wait, dst);
    return dst->revision != rev || dst->anim_frame != before;
}
