// Material Preview's Scene World (Blender's use_scene_world): the scene's World evaluated on the CPU over a small
// equirectangular grid and fitted to Material Preview's world model (studiolight.h's StudioHdri: a sky / horizon /
// ground gradient plus spherical Gaussian lobes), which the viewport's shaders already light and draw with.
#include "world_preview.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "node_preview.h"
#include "platform.h"
#include "render.h"
#include "sky.h"

#define WP_W 128
#define WP_H 64
#define WP_MAP_W WORLD_PREVIEW_SKY_W // the sharp map (world_preview_sky_map): 4 x 4 of its texels per cell of the fit's grid
#define WP_MAP_H WORLD_PREVIEW_SKY_H

static float lum(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

static vec3 cell_dir(int x, int y) {
    float u = ((float)x + 0.5f) / WP_W, v = ((float)y + 0.5f) / WP_H;
    float phi = TL_PI * (1.0f - 2.0f * u), th = TL_PI * (v - 0.5f);
    return v3(cosf(th) * cosf(phi), cosf(th) * sinf(phi), sinf(th));
}

bool world_preview_fit_map(const float* rgb, StudioHdri* out) {
    memset(out, 0, sizeof *out);
    out->name = "Scene World";
    // the gradient: the mean radiance of the upper, middle and lower bands (by solid angle)
    double band[3][4] = { { 0 } };
    for (int y = 0; y < WP_H; y++) {
        float z = sinf(TL_PI * (((float)y + 0.5f) / WP_H - 0.5f)), w = cosf(TL_PI * (((float)y + 0.5f) / WP_H - 0.5f));
        int b = z > 0.35f ? 0 : z < -0.35f ? 2 : 1;
        for (int x = 0; x < WP_W; x++) {
            const float* c = rgb + ((size_t)y * WP_W + x) * 3;
            for (int k = 0; k < 3; k++) band[b][k] += c[k] * w;
            band[b][3] += w;
        }
    }
    for (int k = 0; k < 3; k++) {
        out->sky[k] = band[0][3] > 0 ? (float)(band[0][k] / band[0][3]) : 0.0f;
        out->horizon[k] = band[1][3] > 0 ? (float)(band[1][k] / band[1][3]) : 0.0f;
        out->ground[k] = band[2][3] > 0 ? (float)(band[2][k] / band[2][3]) : 0.0f;
    }
    // what the gradient leaves: bright spots become lobes, the brightest first (each one taken out of the rest)
    float* res = malloc(sizeof(float) * 3 * WP_W * WP_H);
    if (!res) return true;
    for (int y = 0; y < WP_H; y++)
        for (int x = 0; x < WP_W; x++) {
            vec3 d = cell_dir(x, y);
            float t = d.z / 0.15f;
            float g[3];
            for (int k = 0; k < 3; k++) {
                float s = t >= 0 ? fminf(t, 1.0f) : fminf(-t, 1.0f);
                s = s * s * (3.0f - 2.0f * s);
                g[k] = t >= 0 ? out->horizon[k] + (out->sky[k] - out->horizon[k]) * s : out->horizon[k] + (out->ground[k] - out->horizon[k]) * s;
            }
            const float* c = rgb + ((size_t)y * WP_W + x) * 3;
            for (int k = 0; k < 3; k++) res[((size_t)y * WP_W + x) * 3 + k] = fmaxf(c[k] - g[k], 0.0f);
        }
    float da = (2.0f * TL_PI / WP_W) * (TL_PI / WP_H); // solid angle of a cell at the equator
    float mean = 0.0f;
    for (int i = 0; i < WP_W * WP_H; i++) mean += lum(res + i * 3);
    mean /= (float)(WP_W * WP_H);
    for (int lobe = 0; lobe < STUDIO_HDRI_LOBES; lobe++) {
        int best = -1;
        float bl = 0.0f;
        for (int i = 0; i < WP_W * WP_H; i++)
            if (lum(res + i * 3) > bl) bl = lum(res + i * 3), best = i;
        if (best < 0 || bl < 4.0f * mean + 1e-3f) break; // nothing that stands out
        vec3 c = cell_dir(best % WP_W, best / WP_W);
        // the spot: the cells above half its peak within 40 degrees, their energy and spread
        double e[3] = { 0, 0, 0 }, omega = 0.0;
        for (int y = 0; y < WP_H; y++)
            for (int x = 0; x < WP_W; x++) {
                float* r = res + ((size_t)y * WP_W + x) * 3;
                vec3 d = cell_dir(x, y);
                if (v3_dot(d, c) < 0.766f || lum(r) < 0.5f * bl) continue;
                float w = da * cosf(TL_PI * (((float)y + 0.5f) / WP_H - 0.5f));
                for (int k = 0; k < 3; k++) e[k] += r[k] * w;
                omega += w;
                r[0] = r[1] = r[2] = 0.0f;
            }
        // a Gaussian lobe with that energy whose spread covers the spot (2 pi / lambda = its solid angle)
        float lambda = (float)(2.0 * TL_PI / fmax(omega, 1e-4));
        lambda = fminf(fmaxf(lambda, 8.0f), 4000.0f);
        int i = out->lobe_count++;
        out->lobe_dir[i][0] = c.x, out->lobe_dir[i][1] = c.y, out->lobe_dir[i][2] = c.z;
        for (int k = 0; k < 3; k++) out->lobe_col[i][k] = (float)e[k];
        out->lobe_sharp[i] = lambda;
    }
    free(res);
    return true;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static uint64_t world_hash(const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    const NodeTree* t = s->world.tree;
    if (!t) {
        h = fnv(h, s->render.world_color, sizeof s->render.world_color);
        return fnv(h, &s->render.world_strength, sizeof s->render.world_strength);
    }
    int o = nodetree_world_output(t);
    if (o < 0) return h;
    h = node_preview_hash(t, o, 0, 0);
    uint64_t sk = sky_scene_key(s); // a sky's sun object and the clouds' time (the tree doesn't change with them)
    return fnv(h, &sk, sizeof sk);
}

// The sharp map: the World in every direction, rows in parallel (the evaluations only read).
typedef struct MapJob {
    const RenderShaderEval* e;
    float* rgb;
} MapJob;

static void map_row(void* arg, int y) {
    MapJob* j = arg;
    for (int x = 0; x < WP_MAP_W; x++) {
        float u = ((float)x + 0.5f) / WP_MAP_W, v = ((float)y + 0.5f) / WP_MAP_H;
        float phi = TL_PI * (1.0f - 2.0f * u), th = TL_PI * (v - 0.5f);
        vec3 d = v3(cosf(th) * cosf(phi), cosf(th) * sinf(phi), sinf(th));
        render_shader_eval_world(j->e, d, j->rgb + ((size_t)y * WP_MAP_W + x) * 3);
    }
}

static bool eval_sharp_map(const Scene* s, float* rgb) {
    float c[3];
    if (world_constant_radiance(&s->world, &s->render, c) || !s->world.tree) {
        for (int i = 0; i < WP_MAP_W * WP_MAP_H; i++) memcpy(rgb + i * 3, c, sizeof c);
        return true;
    }
    sky_context_set(s); // the sun object, the clouds' time
    RenderShaderEval* e = render_shader_eval_new(s->world.tree, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    sky_context_clear();
    if (!e) return false;
    MapJob j = { e, rgb };
    tl_parallel_for(WP_MAP_H, map_row, &j);
    render_shader_eval_free(e);
    for (int i = 0; i < WP_MAP_W * WP_MAP_H * 3; i++)
        if (!isfinite(rgb[i]) || rgb[i] < 0.0f) rgb[i] = 0.0f;
    return true;
}

bool world_preview_eval_map(const Scene* s, float* rgb) {
    float c[3];
    if (world_constant_radiance(&s->world, &s->render, c) || !s->world.tree) {
        for (int i = 0; i < WP_W * WP_H; i++) memcpy(rgb + i * 3, c, sizeof c);
        return true;
    }
    RenderShaderEval* e = render_shader_eval_new(s->world.tree, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    if (!e) return false;
    for (int y = 0; y < WP_H; y++)
        for (int x = 0; x < WP_W; x++) render_shader_eval_world(e, cell_dir(x, y), rgb + ((size_t)y * WP_W + x) * 3);
    render_shader_eval_free(e);
    return true;
}

static void update_map(const Scene* s);

// One evaluation for both: the sharp map, and the fit's grid as the mean of its 4 x 4 blocks.
static struct {
    StudioHdri fit;
    float* map; // WP_MAP_W x WP_MAP_H RGB
    uint64_t key;
    bool ok, valid;
} g_wp;

static void update(const Scene* s) {
    // in the viewports, moving clouds at their time bucket, still (the map isn't moved by the kernel: sky.h)
    int mode = sky_time_mode();
    if (mode == SKY_TIME_VIEW) sky_set_time_mode(SKY_TIME_STILL);
    update_map(s);
    sky_set_time_mode(mode);
}

static void update_map(const Scene* s) {
    uint64_t h = world_hash(s);
    if (g_wp.valid && h == g_wp.key) return;
    g_wp.valid = true;
    g_wp.key = h;
    g_wp.ok = false;
    if (!g_wp.map) g_wp.map = malloc(sizeof(float) * 3 * WP_MAP_W * WP_MAP_H);
    float* grid = malloc(sizeof(float) * 3 * WP_W * WP_H);
    if (g_wp.map && grid && eval_sharp_map(s, g_wp.map)) {
        enum { B = WP_MAP_W / WP_W };
        for (int y = 0; y < WP_H; y++)
            for (int x = 0; x < WP_W; x++)
                for (int k = 0; k < 3; k++) {
                    float sum = 0.0f;
                    for (int by = 0; by < B; by++)
                        for (int bx = 0; bx < B; bx++) sum += g_wp.map[((size_t)(y * B + by) * WP_MAP_W + x * B + bx) * 3 + k];
                    grid[((size_t)y * WP_W + x) * 3 + k] = sum / (B * B);
                }
        g_wp.ok = world_preview_fit_map(grid, &g_wp.fit);
    }
    free(grid);
}

const StudioHdri* world_preview_hdri(const Scene* s) {
    update(s);
    return g_wp.ok ? &g_wp.fit : NULL;
}

const float* world_preview_sky_map(const Scene* s, uint64_t* key) {
    update(s);
    if (key) *key = g_wp.key;
    return g_wp.ok ? g_wp.map : NULL;
}

int world_preview_map_width(void) { return WP_W; }
int world_preview_map_height(void) { return WP_H; }
