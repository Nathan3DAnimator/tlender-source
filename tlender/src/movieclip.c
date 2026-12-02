// Movie clips: data, cached frames, lens, tracks (movieclip.h).
#include "movieclip.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "scene.h"
#include "tasks.h"
#include "video_in.h"

// --- Clips ------------------------------------------------------------------------------------------------------------

static void object_init(TrackObject* o, const char* name, bool camera) {
    memset(o, 0, sizeof *o);
    snprintf(o->name, sizeof o->name, "%s", name);
    o->used = true;
    o->is_camera = camera;
    o->scale = 1.0f;
    o->error = -1.0f;
    o->orient = mat4_identity();
    o->scene_object = -1;
}

void clip_init(MovieClip* c, const char* name) {
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", name);
    c->frame_start = 1;
    c->fps = 24.0f;
    c->camera.sensor_mm = 36.0f;
    c->camera.focal_mm = 0.0f;
    c->camera.principal[0] = c->camera.principal[1] = -1.0f;
    c->camera.pixel_aspect = 1.0f;
    c->active_track = -1;
    object_init(&c->objects[0], "Camera", true);
    c->active_object = 0;
    c->stab.anchor_frame = 1;
    c->stab.influence_loc = c->stab.influence_rot = c->stab.influence_scale = 1.0f;
    c->stab.target_scale = 1.0f;
    c->stab.max_scale = 2.0f;
    c->default_pattern_px = 21.0f; // Blender's defaults
    c->default_search_px = 71.0f;
    c->default_min_correlation = 0.75f;
    c->default_motion = TRACK_MOTION_LOC;
    c->default_match = TRACK_MATCH_KEYFRAME;
    c->default_prepass = true;
    c->default_normalize = false;
    c->detect_count = 120;
    c->detect_min_distance = 40.0f;
    c->detect_margin = 16.0f;
    c->detect_threshold = 0.02f;
}

static void track_free(MovieTrack* t) {
    free(t->markers);
    t->markers = NULL;
    t->marker_count = t->marker_cap = 0;
}

void clip_free(MovieClip* c) {
    for (int i = 0; i < c->track_count; i++) track_free(&c->tracks[i]);
    free(c->tracks);
    for (int o = 0; o < TL_TRACK_OBJECTS; o++) free(c->objects[o].cams);
    clip_rt_free(c);
    memset(c, 0, sizeof *c);
}

bool clip_copy(MovieClip* dst, const MovieClip* src) {
    *dst = *src;
    dst->rt = NULL;
    dst->tracks = NULL;
    for (int o = 0; o < TL_TRACK_OBJECTS; o++) dst->objects[o].cams = NULL, dst->objects[o].cam_cap = 0;
    bool ok = true;
    if (src->track_count) {
        dst->tracks = calloc((size_t)src->track_count, sizeof *dst->tracks);
        ok = dst->tracks != NULL;
        dst->track_cap = ok ? src->track_count : 0;
        for (int i = 0; ok && i < src->track_count; i++) {
            dst->tracks[i] = src->tracks[i];
            dst->tracks[i].markers = NULL;
            dst->tracks[i].marker_cap = 0;
            if (src->tracks[i].marker_count) {
                dst->tracks[i].markers = malloc(sizeof(TrackMarker) * (size_t)src->tracks[i].marker_count);
                if (!dst->tracks[i].markers) {
                    ok = false;
                    dst->tracks[i].marker_count = 0;
                    break;
                }
                memcpy(dst->tracks[i].markers, src->tracks[i].markers,
                       sizeof(TrackMarker) * (size_t)src->tracks[i].marker_count);
                dst->tracks[i].marker_cap = src->tracks[i].marker_count;
            }
        }
        if (!ok && dst->tracks) {
            for (int i = 0; i < src->track_count; i++) free(dst->tracks[i].markers);
            free(dst->tracks);
            dst->tracks = NULL;
            dst->track_count = dst->track_cap = 0;
        }
    } else {
        dst->track_cap = 0;
    }
    for (int o = 0; ok && o < TL_TRACK_OBJECTS; o++) {
        const TrackObject* so = &src->objects[o];
        if (!so->cam_count) {
            dst->objects[o].cam_count = 0;
            continue;
        }
        dst->objects[o].cams = malloc(sizeof(ReconCamera) * (size_t)so->cam_count);
        if (!dst->objects[o].cams) {
            ok = false;
            dst->objects[o].cam_count = 0;
            break;
        }
        memcpy(dst->objects[o].cams, so->cams, sizeof(ReconCamera) * (size_t)so->cam_count);
        dst->objects[o].cam_cap = so->cam_count;
    }
    return ok;
}

TrackingData* tracking_ensure(Scene* s) {
    if (!s->tracking) {
        s->tracking = calloc(1, sizeof(TrackingData));
        if (s->tracking) s->tracking->active_clip = -1;
    }
    return s->tracking;
}

void tracking_free(TrackingData* t) {
    if (!t) return;
    for (int i = 0; i < t->clip_count; i++) clip_free(&t->clips[i]);
    free(t->clips);
    free(t);
}

TrackingData* tracking_copy(const TrackingData* t) {
    if (!t) return NULL;
    TrackingData* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->active_clip = t->active_clip;
    if (t->clip_count) {
        d->clips = calloc((size_t)t->clip_count, sizeof *d->clips);
        if (!d->clips) {
            free(d);
            return NULL;
        }
        d->clip_cap = t->clip_count;
        for (int i = 0; i < t->clip_count; i++) {
            if (!clip_copy(&d->clips[i], &t->clips[i])) {
                d->clip_count = i;
                tracking_free(d);
                return NULL;
            }
            d->clip_count = i + 1;
        }
    }
    return d;
}

MovieClip* tracking_active_clip(Scene* s) {
    TrackingData* t = s->tracking;
    if (!t || t->active_clip < 0 || t->active_clip >= t->clip_count) return NULL;
    return &t->clips[t->active_clip];
}

int clip_find(const Scene* s, const char* name) {
    const TrackingData* t = s->tracking;
    for (int i = 0; t && name && i < t->clip_count; i++)
        if (strcmp(t->clips[i].name, name) == 0) return i;
    return -1;
}

void clip_touch(MovieClip* c) { c->revision++; }

bool clip_refresh_info(MovieClip* c, char* err, size_t err_cap) {
    const VideoInfo* in = video_info(c->path, c->source);
    if (!in || in->kind == VIDEO_NONE) {
        if (err) snprintf(err, err_cap, "%s", in && in->error[0] ? in->error : TR("Não foi possível abrir o vídeo."));
        return false;
    }
    c->width = in->width;
    c->height = in->height;
    c->frames = in->frame_count > 0 ? in->frame_count : 1;
    if (in->fps > 0) c->fps = (float)in->fps;
    return true;
}

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

int clip_open(Scene* s, const char* path, char* err, size_t err_cap) {
    TrackingData* t = tracking_ensure(s);
    if (!t || !path || !path[0]) {
        if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
        return -1;
    }
    MovieClip c;
    char name[TL_CLIP_NAME_LEN];
    snprintf(name, sizeof name, "%s", base_name(path));
    // A unique name (".001")
    char unique[TL_CLIP_NAME_LEN];
    snprintf(unique, sizeof unique, "%s", name);
    for (int n = 1; clip_find(s, unique) >= 0 && n < 1000; n++) snprintf(unique, sizeof unique, "%.56s.%03d", name, n);
    clip_init(&c, unique);
    snprintf(c.path, sizeof c.path, "%s", path);
    c.source = video_path_is_movie(path) ? VIDEO_MOVIE : VIDEO_SEQUENCE;
    if (!clip_refresh_info(&c, err, err_cap)) {
        clip_free(&c);
        return -1;
    }
    if (t->clip_count == t->clip_cap) {
        int nc = t->clip_cap ? t->clip_cap * 2 : 4;
        MovieClip* nclips = realloc(t->clips, sizeof *nclips * (size_t)nc);
        if (!nclips) {
            clip_free(&c);
            if (err) snprintf(err, err_cap, "%s", TR("Sem memória."));
            return -1;
        }
        t->clips = nclips;
        t->clip_cap = nc;
    }
    t->clips[t->clip_count] = c;
    t->active_clip = t->clip_count;
    return t->clip_count++;
}

void clip_remove(Scene* s, int index) {
    TrackingData* t = s->tracking;
    if (!t || index < 0 || index >= t->clip_count) return;
    clip_free(&t->clips[index]);
    memmove(&t->clips[index], &t->clips[index + 1], sizeof *t->clips * (size_t)(t->clip_count - index - 1));
    t->clip_count--;
    if (t->active_clip >= t->clip_count) t->active_clip = t->clip_count - 1;
}

int clip_scene_to_clip_frame(const MovieClip* c, int scene_frame) {
    return scene_frame - c->frame_start + 1 + c->frame_offset;
}

int clip_clip_to_scene_frame(const MovieClip* c, int clip_frame) {
    return clip_frame + c->frame_start - 1 - c->frame_offset;
}

// --- Lens ----------------------------------------------------------------------------------------------------------

float clip_focal_px(const MovieClip* c) {
    float f = c->camera.focal_mm > 0 ? c->camera.focal_mm : 35.0f; // unknown: a normal lens until solved
    float s = c->camera.sensor_mm > 0 ? c->camera.sensor_mm : 36.0f;
    return f / s * (float)(c->width > 0 ? c->width : 1920);
}

void clip_set_focal_px(MovieClip* c, float f) {
    float s = c->camera.sensor_mm > 0 ? c->camera.sensor_mm : 36.0f;
    if (c->width > 0) c->camera.focal_mm = f * s / (float)c->width;
}

void clip_principal(const MovieClip* c, float* cx, float* cy) {
    *cx = c->camera.principal[0] >= 0 ? c->camera.principal[0] : 0.5f * (float)c->width;
    *cy = c->camera.principal[1] >= 0 ? c->camera.principal[1] : 0.5f * (float)c->height;
}

static void distort_norm(const ClipCamera* cam, float x, float y, float* ox, float* oy) {
    float r2 = x * x + y * y;
    switch (cam->model) {
    case LENS_DIVISION: { // Blender's division model: undistorted = distorted / (1 + k1 r^2 + k2 r^4) (inverted here)
        // x_d / (1 + k1 r_d^2 + k2 r_d^4) = x_u: solved for x_d by fixed point (few iterations, small k)
        float dx = x, dy = y;
        for (int it = 0; it < 20; it++) {
            float rd2 = dx * dx + dy * dy;
            float s = 1.0f + cam->k[0] * rd2 + cam->k[1] * rd2 * rd2;
            dx = x * s, dy = y * s;
        }
        *ox = dx, *oy = dy;
        return;
    }
    case LENS_BROWN: {
        float rad = 1.0f + cam->k[0] * r2 + cam->k[1] * r2 * r2 + cam->k[2] * r2 * r2 * r2;
        *ox = x * rad + 2.0f * cam->p[0] * x * y + cam->p[1] * (r2 + 2.0f * x * x);
        *oy = y * rad + cam->p[0] * (r2 + 2.0f * y * y) + 2.0f * cam->p[1] * x * y;
        return;
    }
    default: {
        float rad = 1.0f + cam->k[0] * r2 + cam->k[1] * r2 * r2 + cam->k[2] * r2 * r2 * r2;
        *ox = x * rad, *oy = y * rad;
    }
    }
}

void clip_distort(const ClipCamera* cam, float f, float cx, float cy, float xn, float yn, float* px, float* py) {
    float dx, dy;
    distort_norm(cam, xn, yn, &dx, &dy);
    *px = f * dx + cx;
    *py = f * cam->pixel_aspect * dy + cy;
}

void clip_undistort(const ClipCamera* cam, float f, float cx, float cy, float px, float py, float* xn, float* yn) {
    float xd = (px - cx) / f, yd = (py - cy) / (f * cam->pixel_aspect);
    if (cam->model == LENS_DIVISION) {
        float r2 = xd * xd + yd * yd;
        float s = 1.0f + cam->k[0] * r2 + cam->k[1] * r2 * r2;
        *xn = xd / s, *yn = yd / s;
        return;
    }
    // Newton on distort(x) = xd (2x2 Jacobian by finite differences: smooth, few iterations)
    float x = xd, y = yd;
    for (int it = 0; it < 12; it++) {
        float ex, ey;
        distort_norm(cam, x, y, &ex, &ey);
        ex -= xd, ey -= yd;
        if (fabsf(ex) + fabsf(ey) < 1e-9f) break;
        const float h = 1e-4f;
        float ax, ay, bx, by;
        distort_norm(cam, x + h, y, &ax, &ay);
        distort_norm(cam, x, y + h, &bx, &by);
        float j00 = (ax - (ex + xd)) / h, j10 = (ay - (ey + yd)) / h;
        float j01 = (bx - (ex + xd)) / h, j11 = (by - (ey + yd)) / h;
        float det = j00 * j11 - j01 * j10;
        if (fabsf(det) < 1e-12f) break;
        x -= (j11 * ex - j01 * ey) / det;
        y -= (-j10 * ex + j00 * ey) / det;
    }
    *xn = x, *yn = y;
}

// --- Tracks --------------------------------------------------------------------------------------------------------

void clip_track_default_color(const char* name, float* rgb) {
    (void)name;
    rgb[0] = 0.0f, rgb[1] = 0.0f, rgb[2] = 0.0f; // black: the theme's colors (selected / tracked / keyframe) show
}

void clip_track_unique_name(const MovieClip* c, char* name, size_t cap) {
    char base[TL_TRACK_NAME_LEN];
    snprintf(base, sizeof base, "%s", name[0] ? name : "Track");
    // One pass over the names marks the numbers taken (the smallest free one, as the search below; the automatic
    // tracking adds thousands of tracks and the search was quadratic in each)
    int nt = c->track_count;
    uint8_t* used = calloc((size_t)nt + 2, 1);
    if (used) {
        char trunc[TL_TRACK_NAME_LEN];
        snprintf(trunc, sizeof trunc, "%.52s", base);
        size_t tl = strlen(trunc);
        for (int i = 0; i < nt; i++) {
            const char* s = c->tracks[i].name;
            if (strcmp(s, base) == 0) {
                used[0] = 1;
                continue;
            }
            if (strncmp(s, trunc, tl) != 0 || s[tl] != '.') continue;
            const char* d = s + tl + 1;
            long v = 0;
            int k = 0;
            for (; d[k] >= '0' && d[k] <= '9' && k < 7; k++) v = v * 10 + (d[k] - '0');
            if (k < 3 || d[k] || v < 1 || v > nt + 1) continue;
            char back[TL_TRACK_NAME_LEN];
            snprintf(back, sizeof back, "%03ld", v);
            if (strcmp(back, d) == 0) used[v] = 1;
        }
        int n = 0;
        while (n <= nt + 1 && used[n]) n++;
        free(used);
        if (n == 0) snprintf(name, cap, "%s", base);
        else snprintf(name, cap, "%.52s.%03d", base, n);
        return;
    }
    for (int n = 0; n < 100000; n++) {
        char cand[TL_TRACK_NAME_LEN];
        if (n == 0) snprintf(cand, sizeof cand, "%s", base);
        else snprintf(cand, sizeof cand, "%.52s.%03d", base, n);
        bool taken = false;
        for (int i = 0; i < c->track_count && !taken; i++) taken = strcmp(c->tracks[i].name, cand) == 0;
        if (!taken) {
            snprintf(name, cap, "%s", cand);
            return;
        }
    }
}

void clip_marker_square_corners(const MovieClip* c, TrackMarker* m, float size_px) {
    float hx = 0.5f * size_px / (float)(c->width > 0 ? c->width : 1);
    float hy = 0.5f * size_px / (float)(c->height > 0 ? c->height : 1);
    m->corners[0][0] = -hx, m->corners[0][1] = -hy;
    m->corners[1][0] = hx, m->corners[1][1] = -hy;
    m->corners[2][0] = hx, m->corners[2][1] = hy;
    m->corners[3][0] = -hx, m->corners[3][1] = hy;
}

int clip_track_add(MovieClip* c, int object, const float* pos, int frame) {
    if (c->track_count == c->track_cap) {
        int nc = c->track_cap ? c->track_cap * 2 : 64;
        MovieTrack* nt = realloc(c->tracks, sizeof *nt * (size_t)nc);
        if (!nt) return -1;
        c->tracks = nt;
        c->track_cap = nc;
    }
    MovieTrack* t = &c->tracks[c->track_count];
    memset(t, 0, sizeof *t);
    char name[TL_TRACK_NAME_LEN] = "Track";
    clip_track_unique_name(c, name, sizeof name);
    snprintf(t->name, sizeof t->name, "%s", name);
    t->object = object;
    t->motion = c->default_motion;
    t->match = c->default_match;
    t->pattern_px = c->default_pattern_px;
    t->search_px = c->default_search_px;
    t->min_correlation = c->default_min_correlation;
    t->weight = 1.0f;
    if (c->default_prepass) t->flags |= TRACK_PREPASS;
    if (c->default_normalize) t->flags |= TRACK_NORMALIZE;
    t->error = 0.0f;
    clip_track_default_color(t->name, t->color);
    TrackMarker m;
    memset(&m, 0, sizeof m);
    m.frame = frame;
    m.pos[0] = pos[0], m.pos[1] = pos[1];
    m.correlation = 1.0f;
    clip_marker_square_corners(c, &m, t->pattern_px);
    if (!clip_track_set_marker(t, &m)) return -1;
    c->revision++;
    return c->track_count++;
}

void clip_track_remove(MovieClip* c, int index) {
    if (index < 0 || index >= c->track_count) return;
    track_free(&c->tracks[index]);
    memmove(&c->tracks[index], &c->tracks[index + 1], sizeof *c->tracks * (size_t)(c->track_count - index - 1));
    c->track_count--;
    if (c->active_track == index) c->active_track = -1;
    else if (c->active_track > index) c->active_track--;
    c->revision++;
}

void clip_tracks_remove_selected(MovieClip* c) {
    for (int i = c->track_count - 1; i >= 0; i--)
        if ((c->tracks[i].flags & TRACK_SELECTED) && !(c->tracks[i].flags & TRACK_LOCKED)) clip_track_remove(c, i);
}

static int marker_index(const MovieTrack* t, int frame, bool* exact) {
    int lo = 0, hi = t->marker_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (t->markers[mid].frame < frame) lo = mid + 1;
        else hi = mid;
    }
    *exact = lo < t->marker_count && t->markers[lo].frame == frame;
    return lo;
}

TrackMarker* clip_track_marker(MovieTrack* t, int frame) {
    bool ex;
    int i = marker_index(t, frame, &ex);
    return ex ? &t->markers[i] : NULL;
}

const TrackMarker* clip_track_marker_c(const MovieTrack* t, int frame) {
    bool ex;
    int i = marker_index(t, frame, &ex);
    return ex ? &t->markers[i] : NULL;
}

TrackMarker* clip_track_set_marker(MovieTrack* t, const TrackMarker* m) {
    bool ex;
    int i = marker_index(t, m->frame, &ex);
    if (ex) {
        t->markers[i] = *m;
        return &t->markers[i];
    }
    if (t->marker_count == t->marker_cap) {
        int nc = t->marker_cap ? t->marker_cap * 2 : 16;
        TrackMarker* nm = realloc(t->markers, sizeof *nm * (size_t)nc);
        if (!nm) return NULL;
        t->markers = nm;
        t->marker_cap = nc;
    }
    memmove(&t->markers[i + 1], &t->markers[i], sizeof *t->markers * (size_t)(t->marker_count - i));
    t->markers[i] = *m;
    t->marker_count++;
    return &t->markers[i];
}

const TrackMarker* clip_track_marker_at(const MovieTrack* t, int frame) {
    bool ex;
    int i = marker_index(t, frame, &ex);
    if (!ex) i--;
    if (i < 0) return NULL;
    const TrackMarker* m = &t->markers[i];
    return (m->flags & MARKER_DISABLED) ? NULL : m;
}

void clip_track_clear_path(MovieTrack* t, int frame, int dir) {
    int w = 0;
    for (int i = 0; i < t->marker_count; i++) {
        int f = t->markers[i].frame;
        bool keep = dir > 0 ? f <= frame : dir < 0 ? f >= frame : f == frame;
        if (keep) t->markers[w++] = t->markers[i];
    }
    t->marker_count = w;
}

bool clip_track_range(const MovieTrack* t, int* first, int* last) {
    int a = 0, b = -1;
    for (int i = 0; i < t->marker_count; i++) {
        if (t->markers[i].flags & MARKER_DISABLED) continue;
        if (b < a) a = t->markers[i].frame;
        b = t->markers[i].frame;
    }
    if (b < a) return false;
    *first = a, *last = b;
    return true;
}

int clip_tracks_on_frame(const MovieClip* c, int object, int frame) {
    int n = 0;
    for (int i = 0; i < c->track_count; i++) {
        if (c->tracks[i].object != object) continue;
        const TrackMarker* m = clip_track_marker_c(&c->tracks[i], frame);
        if (m && !(m->flags & MARKER_DISABLED)) n++;
    }
    return n;
}

bool clip_tracks_join(MovieClip* c, int a, int b) {
    if (a == b || a < 0 || b < 0 || a >= c->track_count || b >= c->track_count) return false;
    MovieTrack* ta = &c->tracks[a];
    const MovieTrack* tb = &c->tracks[b];
    for (int i = 0; i < tb->marker_count; i++) {
        const TrackMarker* m = &tb->markers[i];
        if (m->flags & MARKER_DISABLED) continue;
        TrackMarker* have = clip_track_marker(ta, m->frame);
        if (have && !(have->flags & MARKER_DISABLED)) { // both: the mean (Blender averages them)
            have->pos[0] = 0.5f * (have->pos[0] + m->pos[0]);
            have->pos[1] = 0.5f * (have->pos[1] + m->pos[1]);
            continue;
        }
        if (!clip_track_set_marker(ta, m)) return false;
    }
    clip_track_remove(c, b);
    return true;
}

int clip_tracks_clean(MovieClip* c, int object, int min_frames, float max_error) {
    int removed = 0;
    for (int i = c->track_count - 1; i >= 0; i--) {
        MovieTrack* t = &c->tracks[i];
        if (t->object != object || (t->flags & TRACK_LOCKED)) continue;
        int n = 0;
        for (int k = 0; k < t->marker_count; k++) n += !(t->markers[k].flags & MARKER_DISABLED);
        bool bad = n < min_frames || (max_error > 0 && (t->flags & TRACK_HAS_BUNDLE) && t->error > max_error);
        if (bad) {
            clip_track_remove(c, i);
            removed++;
        }
    }
    return removed;
}

bool clip_frame_excluded(const MovieClip* c, int frame) {
    for (int i = 0; i < c->excl_count; i++)
        if (frame >= c->excl[i][0] && frame <= c->excl[i][1]) return true;
    return false;
}

bool clip_exclude_range(MovieClip* c, int first, int last, bool on) {
    if (first > last) {
        int t = first;
        first = last, last = t;
    }
    // rebuilt as a frame mask over the span the stretches and the new one cover
    int lo = first, hi = last;
    for (int i = 0; i < c->excl_count; i++) {
        lo = c->excl[i][0] < lo ? c->excl[i][0] : lo;
        hi = c->excl[i][1] > hi ? c->excl[i][1] : hi;
    }
    size_t n = (size_t)(hi - lo + 1);
    uint8_t* m = calloc(n, 1);
    if (!m) return false;
    for (int i = 0; i < c->excl_count; i++)
        for (int f = c->excl[i][0]; f <= c->excl[i][1]; f++) m[f - lo] = 1;
    for (int f = first; f <= last; f++) m[f - lo] = on ? 1 : 0;
    int out[TL_CLIP_EXCL][2], k = 0;
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        if (!m[i]) continue;
        size_t j = i;
        while (j + 1 < n && m[j + 1]) j++;
        if (k == TL_CLIP_EXCL) {
            ok = false;
            break;
        }
        out[k][0] = lo + (int)i, out[k][1] = lo + (int)j;
        k++;
        i = j;
    }
    free(m);
    if (!ok) return false;
    memcpy(c->excl, out, sizeof(int[2]) * (size_t)k);
    c->excl_count = k;
    c->revision++;
    return true;
}

int clip_tracks_hide_above(MovieClip* c, int object, float max_px) {
    int n = 0;
    for (int i = 0; i < c->track_count; i++) {
        MovieTrack* t = &c->tracks[i];
        if (t->object != object || (t->flags & (TRACK_HIDDEN | TRACK_LOCKED)) || !(t->flags & TRACK_HAS_BUNDLE)) continue;
        if (t->error <= max_px) continue;
        t->flags = (t->flags | TRACK_HIDDEN) & ~(TRACK_SELECTED | TRACK_HAS_BUNDLE);
        if (c->active_track == i) c->active_track = -1;
        n++;
    }
    if (n) c->revision++;
    return n;
}

// --- Tracking objects --------------------------------------------------------------------------------------------

int clip_object_add(MovieClip* c, const char* name) {
    for (int o = 1; o < TL_TRACK_OBJECTS; o++) {
        if (c->objects[o].used) continue;
        object_init(&c->objects[o], name, false);
        c->revision++;
        return o;
    }
    return -1;
}

void clip_object_clear_solution(TrackObject* o) {
    o->cam_count = 0;
    o->error = -1.0f;
}

static int cam_index(const TrackObject* o, int frame, bool* exact) {
    int lo = 0, hi = o->cam_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (o->cams[mid].frame < frame) lo = mid + 1;
        else hi = mid;
    }
    *exact = lo < o->cam_count && o->cams[lo].frame == frame;
    return lo;
}

const ReconCamera* clip_object_camera(const TrackObject* o, int frame) {
    bool ex;
    int i = cam_index(o, frame, &ex);
    return ex ? &o->cams[i] : NULL;
}

void clip_object_set_camera(TrackObject* o, const ReconCamera* rc) {
    bool ex;
    int i = cam_index(o, rc->frame, &ex);
    if (ex) {
        o->cams[i] = *rc;
        return;
    }
    if (o->cam_count == o->cam_cap) {
        int nc = o->cam_cap ? o->cam_cap * 2 : 64;
        ReconCamera* n = realloc(o->cams, sizeof *n * (size_t)nc);
        if (!n) return;
        o->cams = n;
        o->cam_cap = nc;
    }
    memmove(&o->cams[i + 1], &o->cams[i], sizeof *o->cams * (size_t)(o->cam_count - i));
    o->cams[i] = *rc;
    o->cam_count++;
}

static void r9_to_quat(const float* R, float q[4]) {
    mat4 m = mat4_identity();
    // column-major mat4 from row-major R
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) m.m[k * 4 + r] = R[r * 3 + k];
    quat_from_mat4(m, q);
}

static void quat_to_r9(const float q[4], float* R) {
    mat4 m = mat4_from_quat(q);
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) R[r * 3 + k] = m.m[k * 4 + r];
}

bool clip_object_camera_at(const TrackObject* o, float frame, float R[9], vec3* t) {
    if (o->cam_count == 0) return false;
    int f0 = (int)floorf(frame);
    bool ex;
    int i = cam_index(o, f0, &ex);
    if (ex && frame == (float)f0) {
        memcpy(R, o->cams[i].R, sizeof(float) * 9);
        *t = o->cams[i].t;
        return true;
    }
    // a = last at or before, b = first after
    int ia = ex ? i : i - 1, ib = ex ? i + 1 : i;
    if (ia < 0 || ib >= o->cam_count) {
        int k = ia < 0 ? ib : ia;
        if (k < 0 || k >= o->cam_count) return false;
        if (fabsf(frame - (float)o->cams[k].frame) > 0.5f) return false;
        memcpy(R, o->cams[k].R, sizeof(float) * 9);
        *t = o->cams[k].t;
        return true;
    }
    const ReconCamera *a = &o->cams[ia], *b = &o->cams[ib];
    float u = (frame - (float)a->frame) / (float)(b->frame - a->frame);
    // Interpolate the camera centers and orientations (not t, which mixes rotation)
    float qa[4], qb[4], q[4];
    r9_to_quat(a->R, qa);
    r9_to_quat(b->R, qb);
    quat_slerp(qa, qb, u, q);
    quat_to_r9(q, R);
    vec3 ca, cb;
    // C = -R^T t
    ca.x = -(a->R[0] * a->t.x + a->R[3] * a->t.y + a->R[6] * a->t.z);
    ca.y = -(a->R[1] * a->t.x + a->R[4] * a->t.y + a->R[7] * a->t.z);
    ca.z = -(a->R[2] * a->t.x + a->R[5] * a->t.y + a->R[8] * a->t.z);
    cb.x = -(b->R[0] * b->t.x + b->R[3] * b->t.y + b->R[6] * b->t.z);
    cb.y = -(b->R[1] * b->t.x + b->R[4] * b->t.y + b->R[7] * b->t.z);
    cb.z = -(b->R[2] * b->t.x + b->R[5] * b->t.y + b->R[8] * b->t.z);
    vec3 c = v3_add(ca, v3_scale(v3_sub(cb, ca), u));
    t->x = -(R[0] * c.x + R[1] * c.y + R[2] * c.z);
    t->y = -(R[3] * c.x + R[4] * c.y + R[5] * c.z);
    t->z = -(R[6] * c.x + R[7] * c.y + R[8] * c.z);
    return true;
}

void tracking_restore(Scene* s, const TrackingData* from) {
    TrackingData* old = s->tracking;
    TrackingData* d = tracking_copy(from);
    if (from && !d) return; // no memory: keep what there is
    // the cached frames of a clip of the same file go to its copy
    for (int i = 0; d && old && i < d->clip_count; i++)
        for (int k = 0; k < old->clip_count; k++)
            if (old->clips[k].rt && strcmp(old->clips[k].path, d->clips[i].path) == 0 && !d->clips[i].rt) {
                d->clips[i].rt = old->clips[k].rt;
                old->clips[k].rt = NULL;
            }
    tracking_free(old);
    s->tracking = d;
}

bool track_cancelled(volatile int* cancel) {
    if (cancel && *cancel) return true;
    int id = task_current_id(); // the bound worker's task, or the busy one
    return id && task_cancel_requested(id);
}
