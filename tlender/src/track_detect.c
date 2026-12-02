// Feature detection (Shi-Tomasi corners) and the automatic tracking (tracking.h).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "tasks.h"
#include "tracking.h"
#include "video_in.h"

typedef struct CornerJob {
    const float* img;
    int w, h;
    float* ixx;
    float* ixy;
    float* iyy;
    float* score;
} CornerJob;

// Gradient products per pixel (Sobel / 8)
static void grad_row(void* arg, int y) {
    CornerJob* j = arg;
    int w = j->w, h = j->h;
    int ym = y > 0 ? y - 1 : 0, yp = y + 1 < h ? y + 1 : y;
    const float* r0 = j->img + (size_t)ym * w;
    const float* r1 = j->img + (size_t)y * w;
    const float* r2 = j->img + (size_t)yp * w;
    for (int x = 0; x < w; x++) {
        int xm = x > 0 ? x - 1 : 0, xp = x + 1 < w ? x + 1 : x;
        float gx = (r0[xp] + 2 * r1[xp] + r2[xp] - r0[xm] - 2 * r1[xm] - r2[xm]) * 0.125f;
        float gy = (r2[xm] + 2 * r2[x] + r2[xp] - r0[xm] - 2 * r0[x] - r0[xp]) * 0.125f;
        size_t i = (size_t)y * w + x;
        j->ixx[i] = gx * gx, j->ixy[i] = gx * gy, j->iyy[i] = gy * gy;
    }
}

#define WIN 3 // 7x7 window

// Horizontal box sums (in place into score as temporaries is not possible: separate buffers)
typedef struct BoxJob {
    const float* src[3];
    float* dst[3];
    int w, h;
} BoxJob;

static void box_h_row(void* arg, int y) {
    BoxJob* j = arg;
    for (int c = 0; c < 3; c++) {
        const float* s = j->src[c] + (size_t)y * j->w;
        float* d = j->dst[c] + (size_t)y * j->w;
        for (int x = 0; x < j->w; x++) {
            float acc = 0;
            int a = x - WIN < 0 ? 0 : x - WIN, b = x + WIN >= j->w ? j->w - 1 : x + WIN;
            for (int k = a; k <= b; k++) acc += s[k];
            d[x] = acc;
        }
    }
}

typedef struct MinEigJob {
    const float* hxx;
    const float* hxy;
    const float* hyy;
    float* score;
    int w, h;
} MinEigJob;

static void mineig_row(void* arg, int y) {
    MinEigJob* j = arg;
    int a = y - WIN < 0 ? 0 : y - WIN, b = y + WIN >= j->h ? j->h - 1 : y + WIN;
    for (int x = 0; x < j->w; x++) {
        float sxx = 0, sxy = 0, syy = 0;
        for (int k = a; k <= b; k++) {
            size_t i = (size_t)k * j->w + x;
            sxx += j->hxx[i], sxy += j->hxy[i], syy += j->hyy[i];
        }
        float tr = 0.5f * (sxx + syy);
        float d = sqrtf(0.25f * (sxx - syy) * (sxx - syy) + sxy * sxy);
        j->score[(size_t)y * j->w + x] = tr - d; // the smaller eigenvalue (Shi-Tomasi)
    }
}

typedef struct Cand {
    float s;
    float x, y;
} Cand;

static int cand_cmp(const void* a, const void* b) {
    float sa = ((const Cand*)a)->s, sb = ((const Cand*)b)->s;
    return sa < sb ? 1 : sa > sb ? -1 : 0;
}

static void gray_release(MovieClip* c, TrackFrames* fr, const ClipGray* g) {
    if (fr) track_frames_release(fr, g);
    else clip_gray_release(c, g);
}

static int detect_corners_src(MovieClip* c, TrackFrames* fr, int frame, int count, float min_distance, float margin,
                              float threshold, const float* avoid_px, int navoid, float* out_xy) {
    const ClipGray* g = fr ? track_frames_acquire(fr, frame) : clip_gray_acquire(c, frame);
    if (!g || count <= 0) {
        if (g) gray_release(c, fr, g);
        return 0;
    }
    // Work on a level near 960 pixels wide (corners of the size trackers follow; fast)
    int L = track_gray_first(g);
    while (L + 1 < g->levels && g->w[L] > 1100) L++;
    int w = g->w[L], h = g->h[L];
    float scale = (float)(1 << L);
    size_t np = (size_t)w * h;
    float* buf = malloc(sizeof(float) * np * 7);
    if (!buf) {
        gray_release(c, fr, g);
        return 0;
    }
    float *ixx = buf, *ixy = buf + np, *iyy = buf + np * 2;
    float *hxx = buf + np * 3, *hxy = buf + np * 4, *hyy = buf + np * 5, *score = buf + np * 6;
    CornerJob cj = { g->px[L], w, h, ixx, ixy, iyy, score };
    tl_parallel_for(h, grad_row, &cj);
    BoxJob bj = { { ixx, ixy, iyy }, { hxx, hxy, hyy }, w, h };
    tl_parallel_for(h, box_h_row, &bj);
    MinEigJob mj = { hxx, hxy, hyy, score, w, h };
    tl_parallel_for(h, mineig_row, &mj);
    gray_release(c, fr, g);
    // Local maxima (3x3) above the threshold
    float maxs = 0;
    for (size_t i = 0; i < np; i++)
        if (score[i] > maxs) maxs = score[i];
    float thr = maxs * (threshold > 0 ? threshold : 0.01f);
    int mg = (int)ceilf(margin / scale);
    if (mg < 2) mg = 2;
    int cap = 4096, nc = 0;
    Cand* cand = malloc(sizeof *cand * (size_t)cap);
    for (int y = mg; cand && y < h - mg; y++)
        for (int x = mg; x < w - mg; x++) {
            float s = score[(size_t)y * w + x];
            if (s <= thr) continue;
            bool peak = true;
            for (int dy = -1; dy <= 1 && peak; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    if (!dx && !dy) continue;
                    float o = score[(size_t)(y + dy) * w + x + dx];
                    if (o > s || (o == s && (dy < 0 || (dy == 0 && dx < 0)))) {
                        peak = false;
                        break;
                    }
                }
            if (!peak) continue;
            if (nc == cap) {
                cap *= 2;
                Cand* nn = realloc(cand, sizeof *nn * (size_t)cap);
                if (!nn) break;
                cand = nn;
            }
            // sub-pixel position by a parabola on each axis
            float sl = score[(size_t)y * w + x - 1], sr = score[(size_t)y * w + x + 1];
            float su = score[(size_t)(y - 1) * w + x], sd = score[(size_t)(y + 1) * w + x];
            float ox = 0, oy = 0, den = sl - 2 * s + sr;
            if (den < 0) ox = 0.5f * (sl - sr) / den;
            den = su - 2 * s + sd;
            if (den < 0) oy = 0.5f * (su - sd) / den;
            cand[nc].s = s;
            cand[nc].x = ((float)x + 0.5f + ox) * scale;
            cand[nc].y = ((float)y + 0.5f + oy) * scale;
            nc++;
        }
    free(buf);
    if (!cand) return 0;
    qsort(cand, (size_t)nc, sizeof *cand, cand_cmp);
    // Greedy selection with the minimum distance (a grid of the accepted points)
    float cell = min_distance > 1 ? min_distance : 1;
    int gw = (int)(c->width / cell) + 2, gh = (int)(c->height / cell) + 2;
    int* grid_head = malloc(sizeof(int) * (size_t)gw * gh);
    int* next = malloc(sizeof(int) * (size_t)(nc + navoid + 1));
    float* pts = malloc(sizeof(float) * 2 * (size_t)(nc + navoid + 1));
    int out = 0;
    if (grid_head && next && pts) {
        for (int i = 0; i < gw * gh; i++) grid_head[i] = -1;
        int np2 = 0;
#define ADD_PT(px, py)                                                                                                    \
    do {                                                                                                                  \
        int gx_ = (int)((px) / cell), gy_ = (int)((py) / cell);                                                           \
        if (gx_ < 0) gx_ = 0;                                                                                             \
        if (gy_ < 0) gy_ = 0;                                                                                             \
        if (gx_ >= gw) gx_ = gw - 1;                                                                                      \
        if (gy_ >= gh) gy_ = gh - 1;                                                                                      \
        pts[np2 * 2] = (px), pts[np2 * 2 + 1] = (py);                                                                     \
        next[np2] = grid_head[gy_ * gw + gx_];                                                                            \
        grid_head[gy_ * gw + gx_] = np2++;                                                                                \
    } while (0)
        for (int a = 0; a < navoid; a++) ADD_PT(avoid_px[a * 2], avoid_px[a * 2 + 1]);
        float d2 = min_distance * min_distance;
        for (int i = 0; i < nc && out < count; i++) {
            float x = cand[i].x, y = cand[i].y;
            int gx = (int)(x / cell), gy = (int)(y / cell);
            bool far_ok = true;
            for (int yy = gy - 1; yy <= gy + 1 && far_ok; yy++)
                for (int xx = gx - 1; xx <= gx + 1 && far_ok; xx++) {
                    if (xx < 0 || yy < 0 || xx >= gw || yy >= gh) continue;
                    for (int p = grid_head[yy * gw + xx]; p >= 0; p = next[p]) {
                        float dx = pts[p * 2] - x, dy = pts[p * 2 + 1] - y;
                        if (dx * dx + dy * dy < d2) {
                            far_ok = false;
                            break;
                        }
                    }
                }
            if (!far_ok) continue;
            ADD_PT(x, y);
            out_xy[out * 2] = x, out_xy[out * 2 + 1] = y;
            out++;
        }
#undef ADD_PT
    }
    free(grid_head);
    free(next);
    free(pts);
    free(cand);
    return out;
}

int track_detect_corners(MovieClip* c, int frame, int count, float min_distance, float margin, float threshold,
                         const float* avoid_px, int navoid, float* out_xy) {
    return detect_corners_src(c, NULL, frame, count, min_distance, margin, threshold, avoid_px, navoid, out_xy);
}

// The enabled markers of an object on a frame, in pixels.
static int markers_px(const MovieClip* c, int object, int frame, float* out) {
    int n = 0;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (t->object != object) continue;
        const TrackMarker* m = clip_track_marker_c(t, frame);
        if (!m || (m->flags & MARKER_DISABLED)) continue;
        clip_norm_to_px(c, m->pos, &out[n * 2], &out[n * 2 + 1]);
        n++;
    }
    return n;
}

static int detect_into(MovieClip* c, TrackFrames* fr, int object, int frame, int count, float min_distance,
                       float margin, float threshold, int motion, float pattern, float search) {
    float* avoid = malloc(sizeof(float) * 2 * (size_t)(c->track_count + 1));
    float* xy = malloc(sizeof(float) * 2 * (size_t)(count + 1));
    int made = 0;
    if (avoid && xy) {
        int na = markers_px(c, object, frame, avoid);
        int n = detect_corners_src(c, fr, frame, count, min_distance, margin, threshold, avoid, na, xy);
        for (int i = 0; i < n; i++) {
            float pos[2];
            clip_px_to_norm(c, xy[i * 2], xy[i * 2 + 1], pos);
            int t = clip_track_add(c, object, pos, frame);
            if (t < 0) break;
            MovieTrack* tr = &c->tracks[t];
            tr->flags |= TRACK_SELECTED | TRACK_AUTO;
            if (motion >= 0) tr->motion = (uint8_t)motion;
            if (pattern > 0) {
                tr->pattern_px = pattern;
                clip_marker_square_corners(c, &tr->markers[0], pattern);
            }
            if (search > 0) tr->search_px = search;
            made++;
        }
    }
    free(avoid);
    free(xy);
    return made;
}

int track_detect(MovieClip* c, int object, int frame, int count, float min_distance, float margin, float threshold) {
    for (int i = 0; i < c->track_count; i++) c->tracks[i].flags &= ~TRACK_SELECTED;
    return detect_into(c, NULL, object, frame, count, min_distance, margin, threshold, -1, 0, 0);
}

void auto_track_defaults(AutoTrackSettings* s) {
    memset(s, 0, sizeof *s);
    s->count = 0;
    s->min_length = 10;
    s->motion = TRACK_MOTION_AFFINE;
    s->backward = true;
}


// The forward run's refill: new features where the live tracks dropped under 70% of `count`.
typedef struct AutoFill {
    MovieClip* c;
    TrackFrames* fr;
    int object, count, motion;
    float min_dist, margin, pattern, search;
    double seconds; // detecting
} AutoFill;

static int auto_refill(void* user, int frame, int alive, int** add) {
    AutoFill* a = user;
    *add = NULL;
    if (alive >= (a->count * 7) / 10) return 0;
    double t = tl_time_seconds();
    int before = a->c->track_count;
    detect_into(a->c, a->fr, a->object, frame, a->count - alive, a->min_dist, a->margin, a->c->detect_threshold,
                a->motion, a->pattern, a->search);
    a->seconds += tl_time_seconds() - t;
    int n = a->c->track_count - before;
    if (n <= 0) return 0;
    *add = malloc(sizeof(int) * (size_t)n);
    if (!*add) return 0;
    for (int i = 0; i < n; i++) (*add)[i] = before + i;
    return n;
}

int track_auto(MovieClip* c, int object, int f0, int f1, const AutoTrackSettings* set, volatile int* cancel,
               TrackRunStats* stats) {
    AutoTrackSettings s;
    if (set) s = *set;
    else auto_track_defaults(&s);
    if (c->width <= 0 || c->frames <= 0) return 0;
    if (f0 < 1) f0 = 1;
    if (f1 <= 0 || f1 > c->frames) f1 = c->frames;
    if (f1 <= f0) return 0;
    double t0 = tl_time_seconds();
    bool prof = getenv("TLENDER_TRACK_PROFILE") != NULL;
    double t_fwd = 0, t_bwd = 0;
    if (prof) video_in_decode_stats(NULL, NULL, true);
    TrackRunStats total;
    memset(&total, 0, sizeof total);
    int count = s.count > 0 ? s.count : c->detect_count;
    float size_scale = (float)(c->width > c->height ? c->width : c->height) / 1920.0f;
    if (size_scale < 0.35f) size_scale = 0.35f;
    float pattern = s.pattern_px > 0 ? s.pattern_px : c->default_pattern_px * size_scale;
    float search = s.search_px > 0 ? s.search_px : c->default_search_px * size_scale;
    if (pattern < 9) pattern = 9;
    if (search < pattern + 10) search = pattern + 10;
    float min_dist = c->detect_min_distance * size_scale;
    if (min_dist < pattern) min_dist = pattern;
    float margin = c->detect_margin > search * 0.5f ? c->detect_margin : search * 0.5f;
    // The frames, each decoded once, at the proxy size (4K tracks at 1920)
    int proxy = s.proxy_px;
    const char* pe = getenv("TLENDER_TRACK_PROXY");
    if (proxy <= 0 && pe && atoi(pe) > 0) proxy = atoi(pe);
    if (proxy <= 0) proxy = 1920;
    // (TLENDER_TRACK_NOFR: the clip's frame cache, as before; comparing)
    TrackFrames* fr = getenv("TLENDER_TRACK_NOFR") ? NULL : track_frames_new(c, proxy);
    int plevel = track_frames_level(fr);
    track_frames_set_budget(fr, s.frames_budget);
    int first_new = c->track_count;
    for (int i = 0; i < c->track_count; i++) c->tracks[i].flags &= ~TRACK_SELECTED;
    // Dense (B3): the RealScan's KLT over the same frames (TLENDER_TRACK_DENSE=1 / 0 forces it in tests)
    const char* de = getenv("TLENDER_TRACK_DENSE");
    if (de && de[0]) s.dense = atoi(de) != 0;
    if (s.dense && !fr) {
        fr = track_frames_new(c, proxy);
        plevel = track_frames_level(fr);
        track_frames_set_budget(fr, s.frames_budget);
    }
    if (s.dense && fr) {
        DenseTrackSettings ds;
        dense_track_defaults(&ds);
        const char* dp = getenv("TLENDER_TRACK_DENSE_POINTS");
        ds.max_points = s.dense_points > 0 ? s.dense_points : dp && atoi(dp) > 0 ? atoi(dp) : ds.max_points;
        // TLENDER_TRACK_DENSE_OPTS="age=10 fb=0.3 ncc=0.9 jump=0.8 win=7 every=2 dist=18" (measures)
        const char* dopt = getenv("TLENDER_TRACK_DENSE_OPTS");
        if (dopt) {
            const char* q;
            if ((q = strstr(dopt, "age="))) ds.anchor_max_age = atoi(q + 4);
            if ((q = strstr(dopt, "fb="))) ds.fb_max = (float)atof(q + 3);
            if ((q = strstr(dopt, "ncc="))) ds.ncc_min = (float)atof(q + 4);
            if ((q = strstr(dopt, "jump="))) ds.anchor_jump = (float)atof(q + 5);
            if ((q = strstr(dopt, "win="))) ds.win = atoi(q + 4);
            if ((q = strstr(dopt, "every="))) ds.detect_every = atoi(q + 6);
            if ((q = strstr(dopt, "dist="))) ds.min_dist = (float)atof(q + 5);
        }
        // the grid follows the proxy's size (18 px at 1280, the RealScan's)
        int pw = c->width >> plevel, ph = c->height >> plevel;
        float pscale = (float)(pw > ph ? pw : ph) / 1280.0f;
        if (pscale < 0.5f) pscale = 0.5f;
        ds.min_dist *= pscale;
        TrackRunStats st;
        task_step_push(0, 1.0f);
        track_dense(c, fr, object, f0, f1, &ds, s.min_length, pattern, search, s.motion, cancel, &st);
        c->detect_dense = true; // the clip's tracks are dense (the solve refines the optical center: track_solve)
        task_step_pop();
        total.tracked = st.tracked, total.lost = st.lost, total.rekeyed = st.rekeyed, total.frames = st.frames;
        total.decoded = track_frames_decoded(fr);
        track_frames_free(fr);
        int made = c->track_count - first_new;
        total.seconds = tl_time_seconds() - t0;
        if (prof)
            fprintf(stderr, "[track_auto] denso: %.1f s (proxy nivel %d), %d trilhas, %d marcadores, %d perdidas, %d ancoras novas\n",
                    total.seconds, plevel, made, st.tracked + made, st.lost, st.rekeyed);
        if (stats) *stats = total;
        c->revision++;
        return made;
    }
    // Forward: one sweep, the features detected on f0 and again wherever the live tracks drop under 70%
    AutoFill fill = { c, fr, object, count, s.motion, min_dist, margin, pattern, search, 0 };
    double tq = tl_time_seconds();
    task_step_push(0, s.backward ? 0.75f : 1.0f);
    TrackRunStats st;
    track_run_ex(c, fr, NULL, NULL, 0, f0, 1, f1 - f0, auto_refill, &fill, 5, cancel, &st);
    task_step_pop();
    total.tracked += st.tracked, total.lost += st.lost, total.rekeyed += st.rekeyed;
    total.frames += st.frames;
    t_fwd = tl_time_seconds() - tq - fill.seconds;
    // Backward: the tracks born after f0 go back as far as they can, in one sweep from the latest birth down
    if (s.backward && !track_cancelled(cancel)) {
        int n = 0, top = f0;
        int* born = malloc(sizeof(int) * (size_t)(c->track_count + 1));
        int* from = malloc(sizeof(int) * (size_t)(c->track_count + 1));
        for (int i = first_new; born && from && i < c->track_count; i++) {
            int a, b;
            if (clip_track_range(&c->tracks[i], &a, &b) && a > f0 && a <= f1) {
                born[n] = i, from[n] = a, n++;
                if (a > top) top = a;
            }
        }
        if (n > 0) {
            tq = tl_time_seconds();
            task_step_push(0.75f, 1.0f);
            track_run_ex(c, fr, born, from, n, top, -1, top - f0, NULL, NULL, 0, cancel, &st);
            task_step_pop();
            total.tracked += st.tracked;
            t_bwd = tl_time_seconds() - tq;
        }
        free(born);
        free(from);
    }
    total.decoded = track_frames_decoded(fr);
    track_frames_free(fr);
    // Short tracks go
    for (int i = c->track_count - 1; i >= first_new; i--) {
        MovieTrack* t = &c->tracks[i];
        int good = 0;
        for (int k = 0; k < t->marker_count; k++) good += !(t->markers[k].flags & MARKER_DISABLED);
        if (good < s.min_length) clip_track_remove(c, i);
    }
    int made = c->track_count - first_new;
    for (int i = first_new; i < c->track_count; i++) c->tracks[i].flags |= TRACK_SELECTED;
    total.seconds = tl_time_seconds() - t0;
    if (prof) {
        double dec = 0;
        int ndec = 0;
        video_in_decode_stats(&dec, &ndec, false);
        fprintf(stderr, "[track_auto] %.1f s (proxy nivel %d): deteccao %.1f, ida %.1f, volta %.1f; decodificacao %.1f s em %d quadros\n",
                total.seconds, plevel, fill.seconds, t_fwd, t_bwd, dec, ndec);
    }
    if (stats) *stats = total;
    c->revision++;
    return made;
}
