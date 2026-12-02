// Flipbooks of volumes for game engines (flipbook.h, plan item S12).
#include "flipbook.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "image.h"
#include "image_read.h"
#include "imagelib.h"
#include "imageout.h"
#include "io_common.h"
#include "io_json.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "scene.h"
#include "sim.h"
#include "smoke_gpu.h"
#include "smoke_sim.h"
#include "texexport.h"
#include "volume_object.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

void flipbook_free(Flipbook* fb) {
    if (!fb) return;
    free(fb->color);
    free(fb->motion);
    free(fb->sixway[0]);
    free(fb->sixway[1]);
    memset(fb, 0, sizeof *fb);
}

// The scene at a frame with every simulation caught up (what the timeline shows there).
static void goto_frame(struct Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    sim_catch_up(s, frame);
    scene_evaluate(s, -1);
}

// --- The frames as dense grids ------------------------------------------------------------------------------------------

typedef struct Dense {
    int lo[3], n[3];
    float* v;   // 4 per cell (density, temperature, fuel, flame)
    float* vel; // 2 per cell or NULL: the velocity along X and Z, cells per second
} Dense;

static bool dense_from_packed(const SmokePacked* p, Dense* d) {
    memset(d, 0, sizeof *d);
    if (!p || !p->count) return false;
    int hi[3];
    for (int a = 0; a < 3; a++) d->lo[a] = hi[a] = p->origin[a];
    for (int b = 1; b < p->count; b++)
        for (int a = 0; a < 3; a++) {
            int o = p->origin[b * 3 + a];
            if (o < d->lo[a]) d->lo[a] = o;
            if (o > hi[a]) hi[a] = o;
        }
    for (int a = 0; a < 3; a++) d->n[a] = hi[a] - d->lo[a] + 8;
    d->v = calloc((size_t)d->n[0] * d->n[1] * d->n[2] * 4, sizeof(float));
    if (!d->v) return false;
    for (int b = 0; b < p->count; b++)
        for (int c = 0; c < 512; c++) {
            int i = p->origin[b * 3] - d->lo[0] + (c & 7), j = p->origin[b * 3 + 1] - d->lo[1] + ((c >> 3) & 7);
            int k = p->origin[b * 3 + 2] - d->lo[2] + (c >> 6);
            smoke_packed_cell(p, b, c, &d->v[((size_t)i + (size_t)d->n[0] * ((size_t)j + (size_t)d->n[1] * k)) * 4]);
        }
    return true;
}

static size_t cell(const Dense* d, int i, int j, int k) {
    return (size_t)i + (size_t)d->n[0] * ((size_t)j + (size_t)d->n[1] * k);
}

// The velocity of the cells with something in them, from a vec3 grid (object space per second) brought into the
// cells' index space (index_to_object's inverse).
static bool dense_velocity(Dense* d, const VolumeGrid* vg, mat4 index_to_object) {
    mat4 inv;
    if (!vg || !mat4_inverse(index_to_object, &inv)) return false;
    size_t cells = (size_t)d->n[0] * d->n[1] * d->n[2];
    d->vel = calloc(cells * 2, sizeof(float));
    if (!d->vel) return false;
    for (int k = 0; k < d->n[2]; k++)
        for (int j = 0; j < d->n[1]; j++)
            for (int i = 0; i < d->n[0]; i++) {
                size_t c = cell(d, i, j, k);
                if (!(d->v[c * 4] > 1e-4f || d->v[c * 4 + 3] > 1e-4f)) continue;
                vec3 p = mat4_mul_point(index_to_object, v3((float)(d->lo[0] + i), (float)(d->lo[1] + j), (float)(d->lo[2] + k)));
                float val[3] = { 0, 0, 0 };
                volume_grid_sample(vg, p, val);
                vec3 vi = mat4_mul_dir(inv, v3(val[0], val[1], val[2]));
                d->vel[c * 2] = vi.x;
                d->vel[c * 2 + 1] = vi.z;
            }
    return true;
}

static const VolumeGrid* velocity_grid(const VolumeGridSet* set) {
    static const char* const names[] = { "velocity", "vel", "v" };
    for (int i = 0; set && i < 3; i++) {
        const VolumeGrid* g = volume_set_find(set, names[i]);
        if (g && g->type == VG_VEC3) return g;
    }
    return NULL;
}

// The light's transmittance at every cell from one side: axis 0..2, from the high end (from_hi) or the low end.
static void light_pass(const Dense* d, float sigma, int axis, bool from_hi, float* out) {
    int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;
    for (int u = 0; u < d->n[a1]; u++)
        for (int w = 0; w < d->n[a2]; w++) {
            float od = 0.0f;
            for (int t = 0; t < d->n[axis]; t++) {
                int q[3];
                q[axis] = from_hi ? d->n[axis] - 1 - t : t;
                q[a1] = u, q[a2] = w;
                size_t idx = cell(d, q[0], q[1], q[2]);
                out[idx] = expf(-od);
                od += fmaxf(d->v[idx * 4], 0.0f) * sigma / 64.0f; // the light's optical depth per cell (h in units of the box)
            }
        }
}

// One tile: columns of the grid's X (left to right) and Z (bottom to top), the ray along +Y (into the screen); the
// color lit from above (+Z) with a shadow by columns. `box` is the tile's index range (the same for every frame: no
// jumps). vec_k: cells per second -> tiles per flipbook frame.
static void render_tile(const Dense* d, const VolumeDisplay* disp, const int box_lo[3], const int box_n[3], Flipbook* fb,
                        int x0, int y0, float vec_k) {
    int tile = fb->tile_w;
    float sigma = disp->density * 5.0f;
    float scale = (float)fmaxf((float)box_n[0], (float)box_n[2]) / (float)tile; // cells per pixel
    size_t cells = (size_t)d->n[0] * d->n[1] * d->n[2];
    // light transmittance from the top (the color), and from the six sides (the six-way maps)
    float* tl = calloc(cells, sizeof(float));
    float* six[6] = { 0 };
    bool sixway = fb->sixway[0] && fb->sixway[1];
    if (tl) light_pass(d, sigma, 2, true, tl);
    if (sixway) {
        // A: right (+X), top (+Z), back (+Y); B: left (-X), bottom (-Z), front (-Y)
        static const int axis[6] = { 0, 2, 1, 0, 2, 1 };
        static const bool hi[6] = { true, true, true, false, false, false };
        for (int i = 0; i < 6; i++) {
            six[i] = malloc(cells * sizeof(float));
            if (!six[i]) sixway = false;
            else light_pass(d, sigma, axis[i], hi[i], six[i]);
        }
    }
    bool vectors = fb->motion && d->vel;
    size_t stride = (size_t)fb->w;
    for (int py = 0; py < tile; py++)
        for (int px = 0; px < tile; px++) {
            float L[3] = { 0, 0, 0 }, E[3] = { 0, 0, 0 }, T = 1.0f, S[6] = { 0 }, V[2] = { 0, 0 }, W = 0.0f;
            float fx = box_lo[0] + ((float)px + 0.5f) * scale - 0.5f * ((float)tile * scale - (float)box_n[0]);
            float fz = box_lo[2] + ((float)(tile - 1 - py) + 0.5f) * scale - 0.5f * ((float)tile * scale - (float)box_n[2]);
            int ci = (int)floorf(fx) - d->lo[0], ck = (int)floorf(fz) - d->lo[2];
            if (tl && ci >= 0 && ck >= 0 && ci < d->n[0] && ck < d->n[2])
                for (int cj = 0; cj < d->n[1] && T > 0.004f; cj++) {
                    size_t idx = cell(d, ci, cj, ck);
                    float den = fmaxf(d->v[idx * 4], 0.0f), fl = fmaxf(d->v[idx * 4 + 3], 0.0f);
                    float ext = expf(-den * sigma / 64.0f), w = 1.0f - ext;
                    float light = 0.35f + 1.1f * tl[idx];
                    for (int c = 0; c < 3; c++) L[c] += T * w * (&disp->smoke_color.x)[c] * light;
                    if (sixway)
                        for (int k = 0; k < 6; k++) S[k] += T * w * six[k][idx];
                    if (vectors) {
                        V[0] += T * w * d->vel[idx * 2];
                        V[1] += T * w * d->vel[idx * 2 + 1];
                        W += T * w;
                    }
                    if (fl > 1e-4f) {
                        float rgb[3];
                        smoke_fire_ramp(disp->fire_color, fminf(fl, 1.0f), rgb);
                        float k = 6.0f * disp->flame * fl * fl / 64.0f;
                        for (int c = 0; c < 3; c++) E[c] += T * rgb[c] * k;
                    }
                    T *= ext;
                }
            float a = 1.0f - T;
            size_t o = ((size_t)(y0 + py) * stride + (size_t)(x0 + px)) * 4;
            float e = fmaxf(fmaxf(E[0], E[1]), E[2]);
            float alpha = fminf(1.0f, a + (1.0f - expf(-e)) * (1.0f - a));
            for (int c = 0; c < 3; c++) {
                float lin = (a > 1e-4f ? (1.0f - expf(-L[c] / a)) * a : 0.0f) + (1.0f - expf(-E[c]));
                fb->color[o + c] = alpha > 1e-4f ? fminf(lin / alpha, 1.0f) : 0.0f;
            }
            fb->color[o + 3] = alpha;
            if (fb->motion) {
                fb->motion[o] = W > 1e-6f ? V[0] / W * vec_k : 0.0f;
                fb->motion[o + 1] = W > 1e-6f ? V[1] / W * vec_k : 0.0f;
                fb->motion[o + 2] = 0.0f;
                fb->motion[o + 3] = alpha;
            }
            if (sixway) {
                for (int k = 0; k < 3; k++) {
                    fb->sixway[0][o + k] = a > 1e-4f ? fminf(S[k] / a, 1.0f) : 0.0f;
                    fb->sixway[1][o + k] = a > 1e-4f ? fminf(S[k + 3] / a, 1.0f) : 0.0f;
                }
                fb->sixway[0][o + 3] = alpha;
                fb->sixway[1][o + 3] = 1.0f - expf(-e);
            }
        }
    free(tl);
    for (int i = 0; i < 6; i++) free(six[i]);
}

// The vectors carried past the smoke's edge inside the tile (the nearest covered texel's): an engine moving a frame
// along them reads the texels around the smoke too, where the smoke arrives or leaves.
static void dilate_vectors(Flipbook* fb, int x0, int y0) {
    int t = fb->tile_w;
    float* v = malloc((size_t)t * t * 2 * sizeof(float));
    unsigned char* cov = malloc((size_t)t * t);
    if (v && cov) {
        int covered = 0;
        for (int y = 0; y < t; y++)
            for (int x = 0; x < t; x++) {
                const float* m = &fb->motion[((size_t)(y0 + y) * fb->w + (size_t)(x0 + x)) * 4];
                size_t i = (size_t)y * t + x;
                v[i * 2] = m[0], v[i * 2 + 1] = m[1];
                cov[i] = m[3] > 0.01f;
                covered += cov[i];
            }
        if (covered) {
            texexport_dilate(v, t, t, 2, cov, -1);
            for (int y = 0; y < t; y++)
                for (int x = 0; x < t; x++) {
                    float* m = &fb->motion[((size_t)(y0 + y) * fb->w + (size_t)(x0 + x)) * 4];
                    size_t i = (size_t)y * t + x;
                    m[0] = v[i * 2], m[1] = v[i * 2 + 1];
                }
        }
    }
    free(v);
    free(cov);
}

bool flipbook_render(struct Scene* s, int object, const FlipbookOptions* o, Flipbook* fb, char* err, size_t cap) {
    memset(fb, 0, sizeof *fb);
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_VOLUME) {
        set_err(err, cap, TR("Nenhum objeto Volume para exportar."));
        return false;
    }
    int step = o->step < 1 ? 1 : o->step, tile = o->tile < 8 ? 8 : o->tile;
    int frames = o->end >= o->start ? (o->end - o->start) / step + 1 : 1;
    int c = (int)ceilf(sqrtf((float)frames)), r = (frames + c - 1) / c;
    fb->cols = c, fb->rows = r, fb->frames = frames, fb->tile_w = fb->tile_h = tile;
    fb->w = c * tile, fb->h = r * tile;
    fb->fps = (s->fps > 0.0f ? s->fps : 24.0f) / (float)step;
    size_t px = (size_t)fb->w * fb->h * 4;
    fb->color = calloc(px, sizeof(float));
    if (o->vectors) fb->motion = calloc(px, sizeof(float));
    if (o->sixway) {
        fb->sixway[0] = calloc(px, sizeof(float));
        fb->sixway[1] = calloc(px, sizeof(float));
    }
    if (!fb->color || (o->vectors && !fb->motion) || (o->sixway && (!fb->sixway[0] || !fb->sixway[1]))) {
        flipbook_free(fb);
        set_err(err, cap, TR("Memória insuficiente."));
        return false;
    }
    int keep = s->frame_current;
    // the box over every frame first (the tiles share the framing)
    int box_lo[3] = { 0, 0, 0 }, box_hi[3] = { 0, 0, 0 };
    bool any = false;
    if (o->fixed_box) {
        memcpy(box_lo, o->box_lo, sizeof box_lo);
        memcpy(box_hi, o->box_hi, sizeof box_hi);
        any = true;
    } else
        for (int f = 0; f < frames; f++) {
            goto_frame(s, o->start + f * step);
            VolumeDisplay disp;
            if (!volume_object_display(s, object, &disp) || !disp.packed->any) continue;
            for (int a = 0; a < 3; a++) {
                if (!any || disp.packed->lo[a] < box_lo[a]) box_lo[a] = disp.packed->lo[a];
                if (!any || disp.packed->hi[a] > box_hi[a]) box_hi[a] = disp.packed->hi[a];
            }
            any = true;
        }
    memcpy(fb->box_lo, box_lo, sizeof box_lo);
    memcpy(fb->box_hi, box_hi, sizeof box_hi);
    int box_n[3] = { box_hi[0] - box_lo[0] + 1, box_hi[1] - box_lo[1] + 1, box_hi[2] - box_lo[2] + 1 };
    float scale = fmaxf((float)box_n[0], (float)box_n[2]) / (float)tile; // cells per pixel
    // the velocity: a simulation has it while it simulates the frame, so it is simulated again from its start
    const VolumeData* vd = object_volume_c(s, &s->objects[object]);
    bool sim = vd && vd->source == VOL_SOURCE_SIM;
    if (o->vectors && sim && !smoke_sim_is_baked(s, object)) {
        smoke_sim_reset(s, object);
        smoke_sim_want_velocity(true);
    }
    float vec_k = 1.0f / (fb->fps * scale * (float)tile);
    for (int f = 0; any && f < frames; f++) {
        goto_frame(s, o->start + f * step);
        VolumeDisplay disp;
        Dense d;
        bool has = volume_object_display(s, object, &disp) && dense_from_packed(disp.packed, &d);
        if (!has) continue;
        if (f == 0 || fb->size[0] == 0.0f) {
            float side = scale * (float)tile; // cells of a tile's side
            fb->size[0] = fb->size[1] = side * v3_len(mat4_mul_dir(disp.index_to_object, v3(1, 0, 0)));
        }
        if (o->vectors) {
            const VolumeGrid* vg = velocity_grid(volume_object_grids(s, object));
            if (vg && dense_velocity(&d, vg, disp.index_to_object)) {
                fb->vector_frames++;
                fb->vector_source = sim ? FBV_SIM : FBV_FILE;
            }
        }
        render_tile(&d, &disp, box_lo, box_n, fb, (f % c) * tile, (f / c) * tile, vec_k);
        if (fb->motion && d.vel) dilate_vectors(fb, (f % c) * tile, (f / c) * tile);
        free(d.v);
        free(d.vel);
    }
    if (o->vectors && sim) smoke_sim_want_velocity(false);
    goto_frame(s, keep);
    return true;
}

uint8_t* flipbook_rgba8(const Flipbook* fb) {
    uint8_t* img = malloc((size_t)fb->w * fb->h * 4);
    if (!img) return NULL;
    for (size_t i = 0; i < (size_t)fb->w * fb->h; i++) {
        for (int c = 0; c < 3; c++) img[i * 4 + c] = (uint8_t)(powf(fb->color[i * 4 + c], 1.0f / 2.2f) * 255.0f + 0.5f);
        img[i * 4 + 3] = (uint8_t)(fb->color[i * 4 + 3] * 255.0f + 0.5f);
    }
    return img;
}

// --- Files -----------------------------------------------------------------------------------------------------------

static void base_of(const char* path, char* out, size_t cap) {
    snprintf(out, cap, "%s", path);
    char* dot = strrchr(out, '.');
    char* sep = strrchr(out, '/');
    char* bs = strrchr(out, '\\');
    if (bs > sep) sep = bs;
    if (dot && (!sep || dot > sep)) *dot = 0;
}

static const char* file_name(const char* path) {
    const char* a = strrchr(path, '/');
    const char* b = strrchr(path, '\\');
    if (b > a) a = b;
    return a ? a + 1 : path;
}

static bool write_exr(const char* path, const float* rgba, int w, int h, int depth, char* err, size_t cap) {
    size_t n = (size_t)w * h;
    float* rgb = malloc(n * 3 * sizeof(float));
    float* al = malloc(n * sizeof(float));
    bool ok = rgb && al;
    for (size_t i = 0; ok && i < n; i++) {
        memcpy(&rgb[i * 3], &rgba[i * 4], 3 * sizeof(float));
        al[i] = rgba[i * 4 + 3];
    }
    if (ok) {
        OutputSettings os;
        output_settings_default(&os);
        os.file_format = IMF_OPEN_EXR;
        os.color_mode = IMC_RGBA;
        os.color_depth = depth;
        os.exr_codec = EXR_ZIP;
        OutImage im = { 0 };
        im.w = w, im.h = h, im.linear = rgb, im.display = rgb, im.alpha = al;
        ok = image_write(path, &im, &os, err, cap);
    } else set_err(err, cap, TR("Memória insuficiente."));
    free(rgb);
    free(al);
    return ok;
}

bool flipbook_write(const Flipbook* fb, const char* path, int* files, char* err, size_t cap) {
    char base[1024], p[1100];
    base_of(path, base, sizeof base);
    int n = 0;
    snprintf(p, sizeof p, "%s.exr", base);
    bool ok = write_exr(p, fb->color, fb->w, fb->h, 16, err, cap);
    n += ok;
    if (ok && fb->motion) {
        snprintf(p, sizeof p, "%s_mv.exr", base);
        ok = write_exr(p, fb->motion, fb->w, fb->h, 32, err, cap);
        n += ok;
    }
    for (int k = 0; ok && k < 2 && fb->sixway[0] && fb->sixway[1]; k++) {
        snprintf(p, sizeof p, "%s_6way_%c.exr", base, k ? 'b' : 'a');
        ok = write_exr(p, fb->sixway[k], fb->w, fb->h, 16, err, cap);
        n += ok;
    }
    if (ok) {
        const char* name = file_name(base);
        char f[300];
        JsonWriter w;
        jw_init(&w);
        jw_obj_begin(&w);
        jw_kstr(&w, "generator", "Tlender flipbook 1");
        jw_kint(&w, "columns", fb->cols);
        jw_kint(&w, "rows", fb->rows);
        jw_kint(&w, "frames", fb->frames);
        jw_kint(&w, "tile_width", fb->tile_w);
        jw_kint(&w, "tile_height", fb->tile_h);
        jw_kfloat(&w, "fps", fb->fps);
        jw_kfloats(&w, "tile_size", fb->size, 2);
        jw_kstr(&w, "order", "left to right, top to bottom");
        snprintf(f, sizeof f, "%s.exr", name);
        jw_kstr(&w, "color", f);
        jw_kstr(&w, "color_alpha", "straight");
        if (fb->motion) {
            snprintf(f, sizeof f, "%s_mv.exr", name);
            jw_kstr(&w, "motion_vectors", f);
            jw_kstr(&w, "motion_vector_units", "tiles per frame, x right, y up");
        }
        if (fb->sixway[0] && fb->sixway[1]) {
            jw_key(&w, "six_way");
            jw_arr_begin(&w);
            snprintf(f, sizeof f, "%s_6way_a.exr", name);
            jw_str(&w, f);
            snprintf(f, sizeof f, "%s_6way_b.exr", name);
            jw_str(&w, f);
            jw_arr_end(&w);
            jw_kstr(&w, "six_way_layout", "A: R right (+X), G top (+Z), B back (+Y), A alpha; B: R left (-X), G bottom (-Z), B front (-Y), A emission");
        }
        jw_obj_end(&w);
        snprintf(p, sizeof p, "%s.json", base);
        FILE* jf = !w.fail ? tl_fopen(p, "wb") : NULL;
        ok = jf && fwrite(w.buf, 1, w.len, jf) == w.len;
        if (jf) ok = fclose(jf) == 0 && ok;
        jw_free(&w);
        if (!ok) set_err(err, cap, TR("Não foi possível gravar o arquivo."));
        n += ok;
    }
    if (files) *files = n;
    return ok;
}

// An image as linear straight RGBA floats, top row first (8-bit images: display values, ^2.2 as the writer did).
static float* read_rgba(const char* path, int* w, int* h, char* err, size_t cap) {
    ImageDecoded d;
    memset(&d, 0, sizeof d);
    if (!image_read_file(path, &d, err, cap)) return NULL;
    size_t n = (size_t)d.w * d.h;
    float* out = malloc(n * 4 * sizeof(float));
    if (out) {
        if (d.rgbaf) memcpy(out, d.rgbaf, n * 4 * sizeof(float));
        else
            for (size_t i = 0; i < n * 4; i++) out[i] = (i & 3) == 3 ? d.rgba8[i] / 255.0f : powf(d.rgba8[i] / 255.0f, 2.2f);
    }
    *w = d.w, *h = d.h;
    image_decoded_free(&d);
    return out;
}

static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = n >= 0 && n < (1 << 20) ? malloc((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    fclose(f);
    if (b) b[n] = 0, *len = (size_t)n;
    return b;
}

static bool file_exists(const char* p) {
    uint64_t size;
    bool dir;
    return tl_file_stat(p, &size, NULL, &dir) && !dir;
}

// "smoke_8x8" / "fumaca_4x4_2" in a file name: the grid (columns x rows); false without one.
static bool grid_from_name(const char* name, int* cols, int* rows) {
    for (const char* p = name; *p; p++) {
        if (!isdigit((unsigned char)*p) || (p > name && isdigit((unsigned char)p[-1]))) continue;
        int c = 0, r = 0, n = 0;
        if (sscanf(p, "%d%*[xX]%d%n", &c, &r, &n) == 2 && c > 0 && r > 0 && c <= 64 && r <= 64) {
            *cols = c, *rows = r;
            return true;
        }
    }
    return false;
}

bool flipbook_path(const char* path) {
    const char* dot = path ? strrchr(path, '.') : NULL;
    if (!dot) return false;
    char e[8] = "";
    for (int i = 0; i < 7 && dot[i + 1]; i++) e[i] = (char)tolower((unsigned char)dot[i + 1]);
    return !strcmp(e, "json") || !strcmp(e, "exr") || !strcmp(e, "png") || !strcmp(e, "tga") || !strcmp(e, "tif") ||
           !strcmp(e, "tiff") || !strcmp(e, "jpg") || !strcmp(e, "jpeg") || !strcmp(e, "hdr");
}

bool flipbook_read(const char* path, Flipbook* fb, char* err, size_t cap) {
    memset(fb, 0, sizeof *fb);
    char base[1024], dir[1024], p[1200], color[1200] = "", motion[1200] = "", six[2][1200] = { "", "" };
    base_of(path, base, sizeof base);
    snprintf(dir, sizeof dir, "%s", path);
    char* cut = (char*)file_name(dir);
    *cut = 0;
    const char* dot = strrchr(path, '.');
    bool is_json = dot && (!strcmp(dot, ".json") || !strcmp(dot, ".JSON"));
    if (!is_json) snprintf(color, sizeof color, "%s", path);
    snprintf(p, sizeof p, "%s.json", base);
    size_t len = 0;
    char* text = read_text(p, &len);
    if (is_json && !text) {
        set_err(err, cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    if (text) {
        JsonDoc doc;
        char je[128];
        if (json_parse(text, len, &doc, je, sizeof je)) {
            const JsonValue* r = &doc.root;
            fb->cols = json_get_int(r, "columns", 0);
            fb->rows = json_get_int(r, "rows", 0);
            fb->frames = json_get_int(r, "frames", fb->cols * fb->rows);
            fb->fps = (float)json_get_num(r, "fps", 0.0);
            json_get_floats(r, "tile_size", fb->size, 2);
            const char* c = json_get_str(r, "color", "");
            if (is_json && c[0]) snprintf(color, sizeof color, "%s%s", dir, c);
            const char* m = json_get_str(r, "motion_vectors", "");
            if (m[0]) snprintf(motion, sizeof motion, "%s%s", dir, m);
            const JsonValue* sw = json_get(r, "six_way");
            for (int k = 0; k < 2 && json_len(sw) == 2; k++) snprintf(six[k], sizeof six[k], "%s%s", dir, json_str(json_at(sw, (size_t)k), ""));
            json_free(&doc);
        }
        free(text);
    }
    if (!color[0]) {
        set_err(err, cap, TR("O flipbook não diz qual é a imagem."));
        return false;
    }
    if (fb->cols <= 0 || fb->rows <= 0) {
        if (!grid_from_name(file_name(base), &fb->cols, &fb->rows)) {
            set_err(err, cap, TR("Não sei a grade do flipbook: falta o .json ou o nome com colunas x linhas (fumaca_8x8.png)."));
            return false;
        }
        fb->frames = fb->cols * fb->rows;
    }
    if (!motion[0]) {
        snprintf(p, sizeof p, "%s_mv.exr", base);
        if (file_exists(p)) snprintf(motion, sizeof motion, "%s", p);
    }
    for (int k = 0; k < 2 && !six[0][0]; k++) {
        snprintf(p, sizeof p, "%s_6way_%c.exr", base, k ? 'b' : 'a');
        if (file_exists(p)) snprintf(six[k], sizeof six[k], "%s", p);
    }
    if (!six[1][0]) {
        snprintf(p, sizeof p, "%s_6way_b.exr", base);
        if (file_exists(p)) snprintf(six[1], sizeof six[1], "%s", p);
    }
    fb->color = read_rgba(color, &fb->w, &fb->h, err, cap);
    if (!fb->color) return false;
    fb->tile_w = fb->w / fb->cols, fb->tile_h = fb->h / fb->rows;
    if (fb->tile_w < 1 || fb->tile_h < 1 || fb->frames < 1 || fb->frames > fb->cols * fb->rows) {
        flipbook_free(fb);
        set_err(err, cap, TR("A grade do flipbook não cabe na imagem."));
        return false;
    }
    if (fb->fps <= 0.0f) fb->fps = 24.0f;
    int w, h;
    if (motion[0]) {
        char e2[128];
        fb->motion = read_rgba(motion, &w, &h, e2, sizeof e2);
        if (fb->motion && (w != fb->w || h != fb->h)) {
            free(fb->motion);
            fb->motion = NULL;
        }
        if (fb->motion) fb->vector_source = FBV_FILE;
    }
    for (int k = 0; k < 2 && six[0][0] && six[1][0]; k++) {
        char e2[128];
        fb->sixway[k] = read_rgba(six[k], &w, &h, e2, sizeof e2);
        if (fb->sixway[k] && (w != fb->w || h != fb->h)) {
            free(fb->sixway[k]);
            fb->sixway[k] = NULL;
        }
    }
    if (!fb->sixway[0] || !fb->sixway[1]) {
        free(fb->sixway[0]);
        free(fb->sixway[1]);
        fb->sixway[0] = fb->sixway[1] = NULL;
    }
    return true;
}

// --- The test engine --------------------------------------------------------------------------------------------------

void flipbook_tile_origin(const Flipbook* fb, int f, int* x, int* y) {
    *x = (f % fb->cols) * fb->tile_w;
    *y = (f / fb->cols) * fb->tile_h;
}

// Bilinear inside the tile of frame f (clamped to it: no bleeding from the neighbors), (u, v) with v up.
static void tile_sample(const Flipbook* fb, const float* img, int f, float u, float v, float out[4]) {
    int x0, y0;
    flipbook_tile_origin(fb, f, &x0, &y0);
    float x = u * (float)fb->tile_w - 0.5f, y = (1.0f - v) * (float)fb->tile_h - 0.5f;
    x = fminf(fmaxf(x, 0.0f), (float)fb->tile_w - 1.0f);
    y = fminf(fmaxf(y, 0.0f), (float)fb->tile_h - 1.0f);
    int ix = (int)floorf(x), iy = (int)floorf(y);
    int jx = ix + 1 < fb->tile_w ? ix + 1 : ix, jy = iy + 1 < fb->tile_h ? iy + 1 : iy;
    float fx = x - (float)ix, fy = y - (float)iy;
    const float* a = &img[((size_t)(y0 + iy) * fb->w + (size_t)(x0 + ix)) * 4];
    const float* b = &img[((size_t)(y0 + iy) * fb->w + (size_t)(x0 + jx)) * 4];
    const float* c = &img[((size_t)(y0 + jy) * fb->w + (size_t)(x0 + ix)) * 4];
    const float* d = &img[((size_t)(y0 + jy) * fb->w + (size_t)(x0 + jx)) * 4];
    for (int k = 0; k < 4; k++) out[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
}

// Premultiplied color of a frame at (u, v).
static void color_at(const Flipbook* fb, int f, float u, float v, float out[4]) {
    float s[4];
    tile_sample(fb, fb->color, f, u, v, s);
    // the straight color weighted by alpha, interpolated as straight values at the 4 texels: premultiply after
    for (int k = 0; k < 3; k++) out[k] = s[k] * s[3];
    out[3] = s[3];
}

void flipbook_sample(const Flipbook* fb, float u, float v, float t, bool vectors, float out[4]) {
    if (t < 0.0f) t = 0.0f;
    int last = fb->frames - 1;
    int f0 = (int)floorf(t);
    if (f0 >= last) {
        color_at(fb, last, u, v, out);
        return;
    }
    int f1 = f0 + 1;
    float fr = t - (float)f0;
    float a[4], b[4];
    if (vectors && fb->motion) {
        float ma[4], mb[4];
        tile_sample(fb, fb->motion, f0, u, v, ma);
        tile_sample(fb, fb->motion, f1, u, v, mb);
        color_at(fb, f0, u - ma[0] * fr, v - ma[1] * fr, a);
        color_at(fb, f1, u + mb[0] * (1.0f - fr), v + mb[1] * (1.0f - fr), b);
    } else {
        color_at(fb, f0, u, v, a);
        color_at(fb, f1, u, v, b);
    }
    for (int k = 0; k < 4; k++) out[k] = a[k] * (1.0f - fr) + b[k] * fr;
}

// --- Import into the scene ------------------------------------------------------------------------------------------

static int sock_in(int type, const char* name) {
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static int sock_out(int type, const char* name) {
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nout; i++)
        if (strcmp(d->out[i].name, name) == 0) return i;
    return -1;
}

bool flipbook_import(struct Scene* s, const char* path, struct IoReport* rep, char* err, size_t cap) {
    Flipbook fb;
    if (!flipbook_read(path, &fb, err, cap)) return false;
    char base[1024], folder[1100], first[1300] = "";
    base_of(path, base, sizeof base);
    const char* name = file_name(base);
    snprintf(folder, sizeof folder, "%s_quadros", base);
    if (!tl_make_dirs(folder)) {
        flipbook_free(&fb);
        set_err(err, cap, TR("Não foi possível criar a pasta dos quadros."));
        return false;
    }
    // EXR frames keep the float values; the others go to PNG
    const char* dot = strrchr(path, '.');
    bool exr = dot && (strcmp(dot, ".exr") == 0 || strcmp(dot, ".EXR") == 0 ||
                       ((strcmp(dot, ".json") == 0 || strcmp(dot, ".JSON") == 0)));
    size_t tn = (size_t)fb.tile_w * fb.tile_h;
    float* t = malloc(tn * 4 * sizeof(float));
    uint8_t* t8 = malloc(tn * 4);
    bool ok = t && t8;
    for (int f = 0; ok && f < fb.frames; f++) {
        int x0, y0;
        flipbook_tile_origin(&fb, f, &x0, &y0);
        for (int y = 0; y < fb.tile_h; y++) memcpy(&t[(size_t)y * fb.tile_w * 4], &fb.color[((size_t)(y0 + y) * fb.w + x0) * 4], (size_t)fb.tile_w * 4 * sizeof(float));
        char p[1300];
        snprintf(p, sizeof p, "%s/%s_%04d.%s", folder, name, f + 1, exr ? "exr" : "png");
        if (exr) ok = write_exr(p, t, fb.tile_w, fb.tile_h, 16, err, cap);
        else {
            for (size_t i = 0; i < tn * 4; i++)
                t8[i] = (uint8_t)(((i & 3) == 3 ? fminf(fmaxf(t[i], 0.0f), 1.0f) : powf(fminf(fmaxf(t[i], 0.0f), 1.0f), 1.0f / 2.2f)) * 255.0f + 0.5f);
            ok = png_write_rgba(p, t8, fb.tile_w, fb.tile_h);
            if (!ok) set_err(err, cap, TR("Não foi possível gravar o arquivo."));
        }
        if (f == 0) snprintf(first, sizeof first, "%s", p);
    }
    free(t);
    free(t8);
    int frames = fb.frames;
    float size[2] = { fb.size[0], fb.size[1] };
    float aspect = (float)fb.tile_h / (float)fb.tile_w;
    flipbook_free(&fb);
    if (!ok) return false;
    // the image sequence, the plane and the material
    int img = imagelib_open_media(s, first, exr ? IMAGE_COLORSPACE_NONCOLOR : IMAGE_COLORSPACE_SRGB);
    if (img < 0) {
        set_err(err, cap, TR("Memória insuficiente."));
        return false;
    }
    SceneImage* si = &s->images[img];
    if (si->source != IMAGE_SOURCE_SEQUENCE && frames > 1) imagelib_set_source(s, img, IMAGE_SOURCE_SEQUENCE);
    si = &s->images[img];
    si->user.frames = frames;
    si->user.start = s->frame_start;
    si->user.offset = 0;
    si->user.cyclic = true;
    si->user.auto_refresh = true;
    int o = scene_add_primitive(s, PRIM_PLANE, s->cursor);
    int mi = o >= 0 ? scene_add_material(s, name) : -1;
    if (o < 0 || mi < 0) {
        set_err(err, cap, TR("Memória insuficiente."));
        return false;
    }
    Object* ob = &s->objects[o];
    snprintf(ob->name, sizeof ob->name, "%s", name);
    ob->rot = v3(1.5707963f, 0.0f, 0.0f); // the plane (XY) stands up facing -Y, its V up
    float wdt = size[0] > 0.0f ? size[0] : 2.0f, hgt = size[1] > 0.0f ? size[1] : wdt * aspect;
    ob->scale = v3(wdt * 0.5f, hgt * 0.5f, 1.0f);
    NodeTree* nt = s->materials[mi].tree;
    int bsdf = nodetree_surface_principled(nt);
    int tex = nodetree_add_node(nt, NODE_TEX_IMAGE, -420, 120);
    if (bsdf >= 0 && tex >= 0) {
        Node* n = &nt->nodes[tex];
        imagelib_assign(s, n, img);
        Node* b = &nt->nodes[bsdf];
        int bc = sock_in(NODE_BSDF_PRINCIPLED, "Base Color"), ec = sock_in(NODE_BSDF_PRINCIPLED, "Emission Color");
        int es = sock_in(NODE_BSDF_PRINCIPLED, "Emission Strength"), al = sock_in(NODE_BSDF_PRINCIPLED, "Alpha");
        if (bc >= 0) b->in[bc][0] = b->in[bc][1] = b->in[bc][2] = 0.0f;
        if (es >= 0) b->in[es][0] = 1.0f;
        if (ec >= 0) nodetree_link(nt, tex, sock_out(NODE_TEX_IMAGE, "Color"), bsdf, ec);
        if (al >= 0) nodetree_link(nt, tex, sock_out(NODE_TEX_IMAGE, "Alpha"), bsdf, al);
    }
    object_set_material(ob, mi);
    imagelib_sync(s);
    scene_evaluate(s, -1);
    if (rep) {
        rep->objects++;
        rep->materials++;
        rep->images++;
        rep->frames = frames;
    }
    return true;
}
