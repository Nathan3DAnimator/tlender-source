// Turning the video on the Mocap tab (mocap_rotate.h): the turned copy for the engine, the preview's pixels, and the
// look for a person on its side.
#include "mocap_rotate.h"
#include "mocap_session.h"
#include "mocap_models.h"
#include "mocap_nn.h"
#include "i18n.h"
#include "image.h"
#include "platform.h"
#include "platform_files.h"
#include "video_in.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int mrot_normalize(int d) {
    d %= 360;
    if (d < 0) d += 360;
    return (d + 45) / 90 * 90 % 360;
}

void mrot_size(int w, int h, int rotation, int* ow, int* oh) {
    bool side = rotation == 90 || rotation == 270;
    *ow = side ? h : w, *oh = side ? w : h;
}

void mrot_copy_path(const char* home, const char* original, int rotation, char* out, size_t cap) {
    uint64_t size = 0;
    int64_t mt = 0;
    bool dir;
    tl_file_stat(original, &size, &mt, &dir);
    uint64_t h = 1469598103934665603ull; // FNV-1a of the path (slashes and case as Windows sees them), size and date
    for (const char* p = original; *p; p++) {
        char c = *p == '\\' ? '/' : *p;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        h = (h ^ (uint8_t)c) * 1099511628211ull;
    }
    for (int i = 0; i < 8; i++) h = (h ^ ((size >> (8 * i)) & 255)) * 1099511628211ull;
    for (int i = 0; i < 8; i++) h = (h ^ (((uint64_t)mt >> (8 * i)) & 255)) * 1099511628211ull;
    const char* base = original;
    for (const char* p = original; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    char stem[200];
    snprintf(stem, sizeof stem, "%s", base);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    snprintf(out, cap, "%s/cache/rotated/%016llx/%s_r%d.mp4", home, (unsigned long long)h, stem, mrot_normalize(rotation));
}

void ms_set_rotation(MocapSession* ms, const char* original_in, int rotation) {
    rotation = mrot_normalize(rotation);
    if (!original_in || !original_in[0]) return;
    char original[1024]; // the caller may pass ms->original itself
    snprintf(original, sizeof original, "%s", original_in);
    if (rotation != ms->rotation || strcmp(original, ms->original)) { // another project: the group and the root go
        double s = ms->start, e = ms->end;
        ms_set_video(ms, "", s, e);
    }
    snprintf(ms->original, sizeof ms->original, "%s", original);
    ms->rotation = rotation;
    char path[1200];
    if (rotation && ms->eng.home[0]) mrot_copy_path(ms->eng.home, original, rotation, path, sizeof path);
    else snprintf(path, sizeof path, "%s", original); // no engine yet: the copy's path comes when a queue starts
    ms_set_video(ms, path, ms->start, ms->end);
}

const char* ms_preview_video(const MocapSession* ms) { return ms->original[0] ? ms->original : ms->video; }

void ms_rotate_prepend(MocapSession* ms) {
    if (!ms->rotation || !ms->original[0] || ms->njobs >= MS_MAX_JOBS || ms->head != 0) return;
    char copy[1200];
    mrot_copy_path(ms->eng.home, ms->original, ms->rotation, copy, sizeof copy);
    if (strcmp(copy, ms->video)) { // turned before the engine was open: the copy (another project) from now on
        double s = ms->start, e = ms->end;
        ms_set_video(ms, copy, s, e);
        for (int i = 0; i < ms->njobs; i++)
            for (int a = 0; a + 1 < ms->jobs[i].nargs; a++)
                if (!strcmp(ms->jobs[i].args[a], "--video")) snprintf(ms->jobs[i].args[a + 1], sizeof ms->jobs[i].args[0], "%s", copy);
    }
    bool prepares = false;
    for (int i = 0; i < ms->njobs; i++) prepares |= !strcmp(ms->jobs[i].stage, "prepare");
    uint64_t size = 0;
    int64_t mt;
    bool dir;
    if (!prepares || (tl_file_stat(ms->video, &size, &mt, &dir) && size > 0)) return; // made before: reused
    memmove(&ms->jobs[1], &ms->jobs[0], sizeof ms->jobs[0] * (size_t)ms->njobs);
    ms->njobs++;
    MsJob* j = &ms->jobs[0];
    memset(j, 0, sizeof *j);
    snprintf(j->stage, sizeof j->stage, "@rotate");
    snprintf(j->args[0], sizeof j->args[0], "%s", ms->original);
    snprintf(j->args[1], sizeof j->args[1], "%d", ms->rotation);
    snprintf(j->args[2], sizeof j->args[2], "%s", ms->video);
    j->nargs = 3;
}

bool ms_rotate_start(MocapSession* ms, MsJob* j) {
    char python[1100], script[1100], err[512];
    snprintf(python, sizeof python, "%s/runtime/python.exe", ms->eng.home);
    snprintf(script, sizeof script, "%s/_tlender/tlender_rotate.py", ms->eng.home);
    const char* argv[] = { python, "-I", "-X", "utf8", "-u", "-B", script, "--input", j->args[0], "--rotate", j->args[1], "--output", j->args[2] };
    ms->job = mocap_engine_start_argv(argv, (int)(sizeof argv / sizeof argv[0]), ms->eng.home, err, sizeof err);
    if (!ms->job) {
        snprintf(ms->status, sizeof ms->status, "%s", err);
        return false;
    }
    snprintf(ms->stage, sizeof ms->stage, "rotate");
    ms->head++;
    ms->current = ms->total = 0;
    return true;
}

// --- Pixels -----------------------------------------------------------------------------------------------------------
void mrot_pixels(const uint32_t* s, int W, int H, int rot, bool bottom_first, uint32_t* t) {
    rot = mrot_normalize(rot);
    int ow, oh;
    mrot_size(W, H, rot, &ow, &oh);
    for (int y = 0; y < oh; y++) { // y, x: the output's row from the top and column
        uint32_t* row = t + (size_t)(bottom_first ? oh - 1 - y : y) * ow;
        for (int x = 0; x < ow; x++) {
            int sx, sy; // the source pixel, from the top (clockwise: the source's top left goes to the top right)
            if (rot == 0) sx = x, sy = y;
            else if (rot == 90) sx = y, sy = H - 1 - x;
            else if (rot == 180) sx = W - 1 - x, sy = H - 1 - y;
            else sx = W - 1 - y, sy = x;
            row[x] = s[(size_t)(bottom_first ? H - 1 - sy : sy) * W + sx];
        }
    }
}

void mrot_image(TlImage* im, int rotation) {
    rotation = mrot_normalize(rotation);
    if (!rotation || !im->texels || im->width <= 0 || im->height <= 0) return;
    uint32_t* t = malloc(sizeof(uint32_t) * (size_t)im->width * im->height);
    if (!t) return;
    mrot_pixels(im->texels, im->width, im->height, rotation, true, t);
    free(im->texels);
    im->texels = t;
    mrot_size(im->width, im->height, rotation, &im->width, &im->height);
    im->revision++;
}

// --- Standing up --------------------------------------------------------------------------------------------------------
float mrot_upright_score(const float (*kp)[2], const float* c) {
    const float MIN = 0.3f;
    // shoulders 5 6, hips 11 12, head: nose 0, eyes 1 2, ears 3 4
    float sx = 0, sy = 0, hx = 0, hy = 0, ns = 0, nh = 0;
    for (int i = 5; i <= 6; i++)
        if (c[i] > MIN) sx += kp[i][0], sy += kp[i][1], ns++;
    for (int i = 11; i <= 12; i++)
        if (c[i] > MIN) hx += kp[i][0], hy += kp[i][1], nh++;
    if (!ns || !nh) return 0;
    sx /= ns, sy /= ns, hx /= nh, hy /= nh;
    float vx = sx - hx, vy = sy - hy, len = sqrtf(vx * vx + vy * vy);
    if (len < 1e-3f) return 0;
    float up = -vy / len; // 1: the shoulders straight over the hips (y down)
    float head = 0, nhd = 0, ax = 0, ay = 0;
    for (int i = 0; i <= 4; i++)
        if (c[i] > MIN) ax += kp[i][0], ay += kp[i][1], nhd++;
    if (nhd) {
        ax /= nhd, ay /= nhd;
        float wx = ax - sx, wy = ay - sy, wl = sqrtf(wx * wx + wy * wy);
        head = wl > 1e-3f ? -wy / wl : 0;
    }
    float mean = 0;
    for (int i = 0; i < 17; i++) mean += c[i];
    mean /= 17.0f;
    float s = 0.7f * fmaxf(0, up) + 0.3f * fmaxf(0, head);
    return mean * s;
}

int mrot_suggest(const float score[4]) {
    int best = 0;
    for (int r = 1; r < 4; r++)
        if (score[r] > score[best]) best = r;
    // a clear winner only: someone lying on the floor on purpose must not be turned (the tab only asks anyway)
    if (best == 0 || score[best] < 0.2f || score[best] < 1.6f * score[0] + 0.05f) return 0;
    return best * 90;
}

// --- The look ---------------------------------------------------------------------------------------------------------
#define GUESS_FRAMES 5

struct MrotGuess {
    char video[1024];
    int frames;
    TlThread* th;
    volatile int32_t done, cancel;
    int suggestion;
    float score[4];
    char note[256];
};

static int guess_thread(void* arg) {
    MrotGuess* g = arg;
    char err[256] = "";
    MocapNn* nn = mocap_nn_open(MOCAP_SET_HIGH, MOCAP_NN_BODY, NN_DEVICE_AUTO, err, sizeof err);
    if (!nn) {
        snprintf(g->note, sizeof g->note, TR("Sem as redes do mocap para olhar o vídeo: %s"), err);
        tl_atomic_store(&g->done, 1);
        return 0;
    }
    int seen = 0;
    for (int k = 0; k < GUESS_FRAMES && !tl_atomic_load(&g->cancel); k++) {
        int frame = 1 + (int)((k + 0.5) / GUESS_FRAMES * (g->frames > 1 ? g->frames - 1 : 0));
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(g->video, VIDEO_MOVIE, frame, &w, &h);
        if (!px) continue;
        uint32_t* buf = malloc(sizeof(uint32_t) * (size_t)w * h);
        bool any = false;
        for (int r = 0; r < 4 && buf; r++) {
            int rw, rh;
            mrot_pixels((const uint32_t*)px, w, h, r * 90, false, buf);
            mrot_size(w, h, r * 90, &rw, &rh);
            MocapImage im = { (const uint8_t*)buf, rw, rh, rw * 4, 4 };
            MocapBox boxes[8];
            int n = mocap_nn_detect(nn, &im, boxes, 8, err, sizeof err);
            int best = -1;
            for (int i = 0; i < n; i++) // the largest confident person (the actor)
                if (boxes[i].score > 0.3f &&
                    (best < 0 || (boxes[i].x1 - boxes[i].x0) * (boxes[i].y1 - boxes[i].y0) > (boxes[best].x1 - boxes[best].x0) * (boxes[best].y1 - boxes[best].y0)))
                    best = i;
            if (best < 0) continue;
            MocapBody2D body;
            if (!mocap_nn_body(nn, &im, NULL, &boxes[best], 1, &body, err, sizeof err)) continue;
            g->score[r] += mrot_upright_score((const float(*)[2])body.kp, body.conf) * sqrtf(boxes[best].score);
            any = true;
        }
        seen += any;
        free(buf);
        free(px);
    }
    mocap_nn_close(nn);
    if (seen) {
        for (int r = 0; r < 4; r++) g->score[r] /= (float)seen;
        g->suggestion = mrot_suggest(g->score);
    } else snprintf(g->note, sizeof g->note, "%s", TR("Nenhuma pessoa achada nos quadros olhados."));
    tl_atomic_store(&g->done, 1);
    return 0;
}

MrotGuess* mrot_guess_start(const char* video, int frames) {
    if (!video || !video[0] || frames <= 0) return NULL;
    MrotGuess* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    snprintf(g->video, sizeof g->video, "%s", video);
    g->frames = frames;
    g->th = tl_thread_start(guess_thread, g);
    if (!g->th) {
        free(g);
        return NULL;
    }
    return g;
}

bool mrot_guess_done(MrotGuess* g, int* suggestion, float score[4], char* note, size_t cap) {
    if (!g || !tl_atomic_load(&g->done)) return false;
    if (suggestion) *suggestion = g->suggestion;
    if (score) memcpy(score, g->score, sizeof g->score);
    if (note) snprintf(note, cap, "%s", g->note);
    return true;
}

void mrot_guess_free(MrotGuess* g) {
    if (!g) return;
    tl_atomic_store(&g->cancel, 1);
    if (g->th) tl_thread_join(g->th);
    free(g);
}
