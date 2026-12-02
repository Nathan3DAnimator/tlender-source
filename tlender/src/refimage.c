// Reference images (refimage.h): defaults, geometry and the frames of the animated ones.
#include "refimage.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

void refimage_default_camera(RefImage* r) {
    memset(r, 0, sizeof *r);
    image_user_default(&r->user);
    r->alpha = 0.5f;
    r->scale = 1.0f;
    r->flags = REF_SHOW | REF_EXPANDED | REF_USED;
}

void refimage_default_empty(RefImage* r, bool background) {
    memset(r, 0, sizeof *r);
    image_user_default(&r->user);
    r->alpha = 1.0f;
    r->scale = 1.0f;
    r->offset[0] = r->offset[1] = -0.5f;
    if (background) { // Add > Image > Background: behind everything, in orthographic views looking along it
        r->depth = REF_DEPTH_BACK;
        r->flags = REF_HIDE_PERSP | REF_AXIS_ALIGNED;
    }
}

// --- The animated references' frames ---

typedef struct RefRt {
    char key[96];
    char path[TL_IMAGE_PATH_LEN];
    int kind;
    TlImage img; // its path is "reference:<key>" (the viewport's texture cache keys by it)
    bool seen;
    uint64_t lens_key;   // the lens its frames are undistorted by (0: none)
    int undistorted_rev; // the img revision the remap made
} RefRt;

// --- Undistortion (REF_UNDISTORT) ---

typedef struct UndistJob {
    const uint32_t* in;
    uint32_t* out;
    int w, h;
    const RefLens* lens;
    float sx, sy; // image pixels per clip pixel
} UndistJob;

static void undist_row(void* arg, int y) {
    UndistJob* j = arg;
    const RefLens* L = j->lens;
    int w = j->w, h = j->h;
    for (int x = 0; x < w; x++) {
        // the output pixel's center in clip pixels, through the pinhole, to where the lens put it on the frame
        float X = ((float)x + 0.5f) / j->sx, Y = ((float)(h - 1 - y) + 0.5f) / j->sy; // texels: bottom row first
        float px, py;
        clip_distort(&L->cam, L->f, L->cx, L->cy, (X - L->cx) / L->f, (Y - L->cy) / L->f, &px, &py);
        float fx = px * j->sx - 0.5f, fy = (float)(h - 1) - (py * j->sy - 0.5f);
        uint32_t* o = &j->out[(size_t)y * w + x];
        if (fx < -0.5f || fy < -0.5f || fx > (float)w - 0.5f || fy > (float)h - 0.5f) {
            *o = 0xFF000000u; // outside the footage: black (opaque, as the frame's border)
            continue;
        }
        int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
        float ax = fx - (float)x0, ay = fy - (float)y0;
        int xa = x0 < 0 ? 0 : x0, ya = y0 < 0 ? 0 : y0;
        int xb = x0 + 1 >= w ? w - 1 : x0 + 1, yb = y0 + 1 >= h ? h - 1 : y0 + 1;
        if (xa >= w) xa = w - 1;
        if (ya >= h) ya = h - 1;
        uint32_t c00 = j->in[(size_t)ya * w + xa], c10 = j->in[(size_t)ya * w + xb];
        uint32_t c01 = j->in[(size_t)yb * w + xa], c11 = j->in[(size_t)yb * w + xb];
        uint32_t r = 0;
        for (int k = 0; k < 32; k += 8) {
            float a = (float)((c00 >> k) & 255) * (1 - ax) + (float)((c10 >> k) & 255) * ax;
            float b = (float)((c01 >> k) & 255) * (1 - ax) + (float)((c11 >> k) & 255) * ax;
            r |= (uint32_t)(a + (b - a) * ay + 0.5f) << k;
        }
        *o = r;
    }
}

void refimage_undistort(const uint32_t* in, int w, int h, const RefLens* lens, uint32_t* out) {
    UndistJob j = { in, out, w, h, lens, lens->w > 0 ? (float)w / (float)lens->w : 1.0f,
                    lens->h > 0 ? (float)h / (float)lens->h : 1.0f };
    tl_parallel_for(h, undist_row, &j);
}

static uint64_t lens_key(const RefLens* L) {
    if (!L) return 0;
    uint64_t k = 1469598103934665603ull;
    const unsigned char* b = (const unsigned char*)L;
    for (size_t i = 0; i < sizeof *L; i++) k = (k ^ b[i]) * 1099511628211ull;
    return k ? k : 1;
}

static RefRt* g_rt;
static int g_rt_count, g_rt_cap;

static void make_key(char* out, size_t cap, const char* object_name, int slot) { snprintf(out, cap, "%s/%d", object_name, slot); }

static RefRt* rt_find(const char* key) {
    for (int i = 0; i < g_rt_count; i++)
        if (strcmp(g_rt[i].key, key) == 0) return &g_rt[i];
    return NULL;
}

const TlImage* refimage_texture(const char* object_name, int slot, const char* path) {
    if (!path || !path[0]) return NULL;
    char key[96];
    make_key(key, sizeof key, object_name, slot);
    RefRt* r = rt_find(key);
    if (r && strcmp(r->path, path) == 0 && r->img.texels) return &r->img;
    if (r || video_path_is_movie(path)) return NULL; // an animated one without its frame yet
    return image_cache_get(path);
}

static int g_late; // references of this update still on another frame than the one asked for

void refimage_begin_update(void) {
    for (int i = 0; i < g_rt_count; i++) g_rt[i].seen = false;
    g_late = 0;
}

int refimage_late_count(void) { return g_late; }

static double g_camera_shown_at = -1.0;
void refimage_note_camera_shown(void) { g_camera_shown_at = tl_time_seconds(); }
bool refimage_camera_shown(double within) {
    return g_camera_shown_at >= 0.0 && tl_time_seconds() - g_camera_shown_at <= within;
}

bool refimage_update_one(const char* object_name, int slot, const char* path, int kind, const ImageUser* u, int frame,
                         bool wait, double max_wait, int prefetch, const RefLens* lens) {
    if (!path || !path[0] || kind == VIDEO_NONE) return false;
    char key[96];
    make_key(key, sizeof key, object_name, slot);
    RefRt* r = rt_find(key);
    if (r && (strcmp(r->path, path) != 0 || r->kind != kind)) { // another image now
        image_data_free(&r->img);
        r->img.anim_frame = -1;
        snprintf(r->path, sizeof r->path, "%s", path);
        r->kind = kind;
    }
    if (!r) {
        if (g_rt_count == g_rt_cap) {
            int nc = g_rt_cap ? g_rt_cap * 2 : 8;
            RefRt* q = realloc(g_rt, sizeof *q * (size_t)nc);
            if (!q) return false;
            g_rt = q;
            g_rt_cap = nc;
        }
        r = &g_rt[g_rt_count++];
        memset(r, 0, sizeof *r);
        snprintf(r->key, sizeof r->key, "%s", key);
        snprintf(r->path, sizeof r->path, "%s", path);
        snprintf(r->img.path, sizeof r->img.path, "reference:%s", key);
        r->img.anim_frame = -1;
        r->kind = kind;
    }
    r->seen = true;
    r->img.anim_kind = kind;
    uint64_t lk = lens_key(lens);
    if (lk != r->lens_key) { // another lens (or none now): the frame decoded again
        r->lens_key = lk;
        r->img.anim_frame = -1;
    }
    if (!u->auto_refresh && r->img.anim_frame >= 0) return false;
    int n = image_user_frame(u, frame), rev = r->img.revision;
    if (wait && max_wait >= 0) {
        // the interface: the frame when it comes in time, else the one it had (the decoder goes on: the next update)
        if (!video_in_show_within(path, kind, n, max_wait, &r->img) && !r->img.error[0]) {
            int shown = video_in_resolve(path, kind, n);
            if (shown != -1 && r->img.anim_frame != shown) g_late++;
        }
    } else {
        video_in_show(path, kind, n, wait || r->img.anim_frame < 0, &r->img);
    }
    // a new frame through the lens, in place (its revision bumped: the viewport uploads it once)
    if (lens && r->img.texels && r->img.revision != r->undistorted_rev && r->img.width > 0 && r->img.height > 0) {
        uint32_t* out = malloc(sizeof(uint32_t) * (size_t)r->img.width * r->img.height);
        if (out) {
            refimage_undistort(r->img.texels, r->img.width, r->img.height, lens, out);
            free(r->img.texels);
            if (r->img.raw) free(r->img.raw), r->img.raw = NULL;
            if (r->img.opaque) free(r->img.opaque), r->img.opaque = NULL;
            r->img.texels = out;
            r->img.has_alpha = false;
            r->img.revision++;
            r->undistorted_rev = r->img.revision;
        }
    }
    if (prefetch > 0) {
        int list[65], k = 0;
        list[k++] = n;
        for (int d = 1; d <= prefetch && k < 65; d++) list[k++] = image_user_frame(u, frame + d);
        video_in_prefetch(path, kind, list, k);
    }
    return r->img.revision != rev;
}

void refimage_end_update(void) {
    int k = 0;
    for (int i = 0; i < g_rt_count; i++) {
        if (!g_rt[i].seen) {
            image_data_free(&g_rt[i].img);
            continue;
        }
        g_rt[k++] = g_rt[i];
    }
    g_rt_count = k;
}

void refimage_free_all(void) {
    for (int i = 0; i < g_rt_count; i++) image_data_free(&g_rt[i].img);
    free(g_rt);
    g_rt = NULL;
    g_rt_count = g_rt_cap = 0;
}

int refimage_runtime_count(void) { return g_rt_count; }

// --- Geometry ---

float refimage_aspect(const TlImage* im) {
    const TlImage* t = image_first_tile(im);
    return t && t->width > 0 && t->height > 0 ? (float)t->width / (float)t->height : 1.0f;
}

void refimage_empty_quad(float size, float aspect, const float offset[2], vec3 out[4]) {
    // the longer side is `size` (Blender's image empties)
    float sx = aspect >= 1.0f ? size : size * aspect, sy = aspect >= 1.0f ? size / aspect : size;
    static const float UV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int i = 0; i < 4; i++) out[i] = v3(sx * (offset[0] + UV[i][0]), sy * (offset[1] + UV[i][1]), 0.0f);
}

bool refimage_empty_visible(const RefImage* r, vec3 normal, vec3 view_dir, bool ortho) {
    if ((r->flags & REF_HIDE_ORTHO) && ortho) return false;
    if ((r->flags & REF_HIDE_PERSP) && !ortho) return false;
    vec3 n = v3_norm(normal), d = v3_norm(view_dir);
    float facing = -v3_dot(d, n); // > 0: the front (+Z) side faces the viewer
    if (r->side == REF_SIDE_FRONT && facing < 0.0f) return false;
    if (r->side == REF_SIDE_BACK && facing > 0.0f) return false;
    if (r->flags & REF_AXIS_ALIGNED) { // Blender: the Z axis projected on the view plane is (almost) nothing
        vec3 p = v3_sub(n, v3_scale(d, v3_dot(n, d)));
        if (v3_dot(p, p) > 1e-5f) return false;
    }
    return true;
}

void refimage_camera_quad(const RefImage* r, float aspect, float half_w, float half_h, float out[4][2]) {
    float cw = 2.0f * half_w, ch = 2.0f * half_h, cam_aspect = ch > 0.0f ? cw / ch : 1.0f;
    float iw, ih; // the image's size in frame units
    if (r->frame_method == REF_FRAME_CROP) { // covers the frame
        if (aspect > cam_aspect) iw = ch * aspect, ih = ch;
        else iw = cw, ih = cw / aspect;
    } else if (r->frame_method == REF_FRAME_FIT) { // inside the frame
        if (aspect > cam_aspect) iw = cw, ih = cw / aspect;
        else iw = ch * aspect, ih = ch;
    } else { // stretched over the frame
        iw = cw, ih = ch;
    }
    float s = r->scale, sx = (r->flags & REF_FLIP_X) ? -s : s, sy = (r->flags & REF_FLIP_Y) ? -s : s;
    float c = cosf(-r->rotation), sn = sinf(-r->rotation);
    static const float UV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int i = 0; i < 4; i++) {
        float x = (UV[i][0] - 0.5f) * iw * sx, y = (UV[i][1] - 0.5f) * ih * sy;
        out[i][0] = c * x - sn * y + r->offset[0];
        out[i][1] = sn * x + c * y + r->offset[1];
    }
}
