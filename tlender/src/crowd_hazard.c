// The dangers a crowd runs from (crowd_hazard.h).
#include "crowd_hazard.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "liquid.h"
#include "platform.h"
#include "scene.h"
#include "sim.h"
#include "volume_grid.h"
#include "volume_object.h"

struct CrowdHazard {
    int nx, ny;
    float cell, x0, y0;
    float* raw;     // the danger measured in each cell (0 none)
    float* danger;  // ...spread around over the distance
    float* level;   // scratch: the liquid's level per cell (world z)
    unsigned serial;
    uint32_t mask_hash;
    CrowdHazardStats st;
};

void crowd_hazard_defaults(CrowdHazardSettings* h) {
    h->fire = h->water = true;
    h->temperature = 0.25f;
    h->depth = 0.25f;
    h->distance = 4.0f;
    h->height = 1.8f;
}

bool crowd_hazard_domains_box(Scene* s, bool fire, bool water, float lo[2], float hi[2]) {
    bool any = false;
    for (int kind = 0; kind < 2; kind++) {
        const SimType* t = (kind == 0 ? fire : water) ? sim_type_find(kind == 0 ? "SMOKE" : "LIQUID") : NULL;
        int n = t && t->count ? t->count(s) : 0;
        for (int i = 0; i < n; i++) {
            char name[96];
            int obj = -1;
            if (t->instance) t->instance(s, i, name, sizeof name, &obj);
            if (obj < 0 || obj >= s->object_count) continue;
            mat4 w = object_matrix(&s->objects[obj]);
            for (int k = 0; k < 8; k++) { // (a domain's object is a box of -1..1 scaled)
                vec3 p = mat4_mul_point(w, v3((k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : -1.0f, (k & 4) ? 1.0f : -1.0f));
                lo[0] = any ? fminf(lo[0], p.x) : p.x, lo[1] = any ? fminf(lo[1], p.y) : p.y;
                hi[0] = any ? fmaxf(hi[0], p.x) : p.x, hi[1] = any ? fmaxf(hi[1], p.y) : p.y;
                any = true;
            }
        }
    }
    return any;
}

CrowdHazard* crowd_hazard_create(const float lo[2], const float hi[2], float cell) {
    CrowdHazard* h = calloc(1, sizeof *h);
    if (!h) return NULL;
    if (!(cell > 0.05f)) cell = 0.05f;
    float w = hi[0] - lo[0], d = hi[1] - lo[1];
    if (!(w > 0.0f)) w = cell;
    if (!(d > 0.0f)) d = cell;
    float big = w > d ? w : d;
    if (big / cell > 512.0f) cell = big / 512.0f;
    h->cell = cell;
    h->x0 = lo[0], h->y0 = lo[1];
    h->nx = (int)ceilf(w / cell) + 1;
    h->ny = (int)ceilf(d / cell) + 1;
    size_t n = (size_t)h->nx * h->ny;
    h->raw = calloc(n, sizeof *h->raw);
    h->danger = calloc(n, sizeof *h->danger);
    h->level = malloc(sizeof *h->level * n);
    if (!h->raw || !h->danger || !h->level) {
        crowd_hazard_free(h);
        return NULL;
    }
    h->st.cells = (int)n;
    return h;
}

void crowd_hazard_free(CrowdHazard* h) {
    if (!h) return;
    free(h->raw), free(h->danger), free(h->level);
    free(h);
}

CrowdHazardStats crowd_hazard_stats(const CrowdHazard* h) { return h ? h->st : (CrowdHazardStats){ 0 }; }
unsigned crowd_hazard_serial(const CrowdHazard* h) { return h ? h->serial : 0; }

// The measured danger spread around: each cell takes the largest of its own and its neighbors' less what the way to
// them costs (the danger falls to nothing over `distance`). Two sweeps (a chamfer), then the serial of the dangerous set.
static void spread(CrowdHazard* h, float distance) {
    int nx = h->nx, ny = h->ny;
    size_t n = (size_t)nx * ny;
    // (what spreads is the danger up to the threshold: however hot the fire, it is seen from `distance`, not further)
    for (size_t c = 0; c < n; c++) h->danger[c] = h->raw[c] > 1.0f ? 1.0f : h->raw[c];
    float fall = distance > h->cell ? h->cell / distance : 1.0f; // per cell of way
    float d1 = fall, d2 = fall * 1.41421356f;
    for (int pass = 0; pass < 2; pass++) {
        for (int yy = 0; yy < ny; yy++) {
            int y = pass ? ny - 1 - yy : yy;
            for (int xx = 0; xx < nx; xx++) {
                int x = pass ? nx - 1 - xx : xx;
                float v = h->danger[y * nx + x];
                int sy = pass ? 1 : -1, sx = pass ? 1 : -1;
                // the four neighbors already swept
                if (x + sx >= 0 && x + sx < nx) v = fmaxf(v, h->danger[y * nx + x + sx] - d1);
                if (y + sy >= 0 && y + sy < ny) {
                    v = fmaxf(v, h->danger[(y + sy) * nx + x] - d1);
                    if (x + sx >= 0 && x + sx < nx) v = fmaxf(v, h->danger[(y + sy) * nx + x + sx] - d2);
                    if (x - sx >= 0 && x - sx < nx) v = fmaxf(v, h->danger[(y + sy) * nx + x - sx] - d2);
                }
                h->danger[y * nx + x] = v;
            }
        }
    }
    // Inside the danger the value keeps growing with the way to the nearest safe cell (1 at the edge, 2 a `distance`
    // in): its gradient there is the way out, whatever the fire's heat or the water's depth do from cell to cell.
    float* in = h->level; // (scratch)
    for (size_t c = 0; c < n; c++) in[c] = h->raw[c] >= 1.0f ? 1e9f : 0.0f;
    for (int pass = 0; pass < 2; pass++) {
        for (int yy = 0; yy < ny; yy++) {
            int y = pass ? ny - 1 - yy : yy;
            for (int xx = 0; xx < nx; xx++) {
                int x = pass ? nx - 1 - xx : xx;
                float v = in[y * nx + x];
                if (v == 0.0f) continue;
                int sy = pass ? 1 : -1, sx = pass ? 1 : -1;
                if (x + sx >= 0 && x + sx < nx) v = fminf(v, in[y * nx + x + sx] + 1.0f);
                else v = fminf(v, 1.0f); // (beyond the grid there is no danger)
                if (y + sy >= 0 && y + sy < ny) {
                    v = fminf(v, in[(y + sy) * nx + x] + 1.0f);
                    if (x + sx >= 0 && x + sx < nx) v = fminf(v, in[(y + sy) * nx + x + sx] + 1.41421356f);
                    if (x - sx >= 0 && x - sx < nx) v = fminf(v, in[(y + sy) * nx + x - sx] + 1.41421356f);
                } else v = fminf(v, 1.0f);
                in[y * nx + x] = v;
            }
        }
    }
    uint32_t hash = 2166136261u;
    for (size_t c = 0; c < n; c++) {
        if (in[c] > 0.0f) h->danger[c] = 1.0f + fminf(in[c], 1e6f) * fall;
        // (what the paths care about: where the danger is, in steps of a quarter)
        uint32_t q = (uint32_t)(h->danger[c] > 4.0f ? 16.0f : h->danger[c] * 4.0f);
        hash = (hash ^ q) * 16777619u;
    }
    if (hash != h->mask_hash) {
        h->mask_hash = hash;
        h->serial++;
    }
}

void crowd_hazard_set_test(CrowdHazard* h, float x, float y, float radius, float value, float distance) {
    if (!h) return;
    for (int cy = 0; cy < h->ny; cy++)
        for (int cx = 0; cx < h->nx; cx++) {
            float px = h->x0 + ((float)cx + 0.5f) * h->cell - x, py = h->y0 + ((float)cy + 0.5f) * h->cell - y;
            if (px * px + py * py <= radius * radius) h->raw[cy * h->nx + cx] = value;
        }
    spread(h, distance);
}

void crowd_hazard_update(CrowdHazard* h, Scene* s, const CrowdHazardSettings* set, float (*ground)(void* user, float x, float y),
                         void* user) {
    if (!h || !s || !set) return;
    double t0 = tl_time_seconds();
    int nx = h->nx, ny = h->ny;
    size_t n = (size_t)nx * ny;
    memset(h->raw, 0, sizeof *h->raw * n);
    int cells = h->st.cells;
    memset(&h->st, 0, sizeof h->st);
    h->st.cells = cells;
    // The gas: every domain of the "SMOKE" simulation type; its temperature (and flame) read over each cell, from the
    // ground up to an agent's height
    const SimType* gas = set->fire ? sim_type_find("SMOKE") : NULL;
    int ng = gas && gas->count ? gas->count(s) : 0;
    for (int i = 0; i < ng; i++) {
        char name[96];
        int obj = -1;
        if (gas->instance) gas->instance(s, i, name, sizeof name, &obj);
        if (obj < 0 || obj >= s->object_count) continue;
        const VolumeGridSet* grids = volume_object_grids(s, obj);
        const VolumeGrid* temp = grids ? volume_set_find(grids, "temperature") : NULL;
        const VolumeGrid* flame = grids ? volume_set_find(grids, "flame") : NULL;
        if (!temp && !flame) continue;
        mat4 w = object_matrix(&s->objects[obj]), inv;
        if (!mat4_inverse(w, &inv)) continue; // (the domain's grids are in its object's space)
        h->st.gas_domains++;
        // the domain's box on the ground plane: only the cells under it
        float blo[2] = { 1e30f, 1e30f }, bhi[2] = { -1e30f, -1e30f };
        for (int k = 0; k < 8; k++) {
            vec3 p = mat4_mul_point(w, v3((k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : -1.0f, (k & 4) ? 1.0f : -1.0f));
            blo[0] = fminf(blo[0], p.x), blo[1] = fminf(blo[1], p.y);
            bhi[0] = fmaxf(bhi[0], p.x), bhi[1] = fmaxf(bhi[1], p.y);
        }
        int x0 = (int)floorf((blo[0] - h->x0) / h->cell), x1 = (int)floorf((bhi[0] - h->x0) / h->cell);
        int y0 = (int)floorf((blo[1] - h->y0) / h->cell), y1 = (int)floorf((bhi[1] - h->y0) / h->cell);
        x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
        x1 = x1 >= nx ? nx - 1 : x1, y1 = y1 >= ny ? ny - 1 : y1;
        float top = set->height > 0.2f ? set->height : 0.2f;
        for (int cy = y0; cy <= y1; cy++)
            for (int cx = x0; cx <= x1; cx++) {
                float px = h->x0 + ((float)cx + 0.5f) * h->cell, py = h->y0 + ((float)cy + 0.5f) * h->cell;
                float gz = ground ? ground(user, px, py) : 0.0f;
                float heat = 0.0f;
                for (int k = 0; k < 4; k++) {
                    vec3 q = mat4_mul_point(inv, v3(px, py, gz + top * ((float)k + 0.5f) / 4.0f));
                    float v = 0.0f;
                    if (temp) {
                        volume_grid_sample(temp, q, &v);
                        heat = fmaxf(heat, v);
                    }
                    if (flame) {
                        v = 0.0f;
                        volume_grid_sample(flame, q, &v);
                        heat = fmaxf(heat, v);
                    }
                }
                if (heat <= 0.0f) continue;
                h->st.max_temperature = fmaxf(h->st.max_temperature, heat);
                float dg = heat / fmaxf(set->temperature, 1e-4f);
                if (dg >= 1.0f) h->st.fire_cells++;
                if (dg > h->raw[cy * nx + cx]) h->raw[cy * nx + cx] = dg;
            }
    }
    // The liquid: every domain of the "LIQUID" type; the highest liquid over each cell against the ground there
    const SimType* liq = set->water ? sim_type_find("LIQUID") : NULL;
    int nl = liq && liq->count ? liq->count(s) : 0;
    for (int i = 0; i < nl; i++) {
        char name[96];
        int obj = -1;
        if (liq->instance) liq->instance(s, i, name, sizeof name, &obj);
        if (obj < 0 || obj >= s->object_count) continue;
        for (size_t c = 0; c < n; c++) h->level[c] = -1e30f;
        float lo[2] = { h->x0, h->y0 };
        if (liquid_level_columns(s, obj, lo, h->cell, nx, ny, h->level) <= 0) continue;
        h->st.liquid_domains++;
        for (int cy = 0; cy < ny; cy++)
            for (int cx = 0; cx < nx; cx++) {
                float lv = h->level[cy * nx + cx];
                if (lv < -1e29f) continue;
                float px = h->x0 + ((float)cx + 0.5f) * h->cell, py = h->y0 + ((float)cy + 0.5f) * h->cell;
                float depth = lv - (ground ? ground(user, px, py) : 0.0f);
                if (depth <= 0.0f) continue;
                h->st.max_depth = fmaxf(h->st.max_depth, depth);
                float dg = depth / fmaxf(set->depth, 1e-4f);
                if (dg >= 1.0f) h->st.water_cells++;
                if (dg > h->raw[cy * nx + cx]) h->raw[cy * nx + cx] = dg;
            }
    }
    spread(h, set->distance);
    h->st.ms = (tl_time_seconds() - t0) * 1e3;
}

float crowd_hazard_at(const CrowdHazard* h, float x, float y, float* gx, float* gy) {
    if (gx) *gx = 0.0f;
    if (gy) *gy = 0.0f;
    if (!h) return 0.0f;
    float fx = (x - h->x0) / h->cell - 0.5f, fy = (y - h->y0) / h->cell - 0.5f;
    int ix = (int)floorf(fx), iy = (int)floorf(fy);
    float tx = fx - (float)ix, ty = fy - (float)iy;
    float v[2][2];
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            int cx = ix + i, cy = iy + j;
            v[j][i] = cx < 0 || cy < 0 || cx >= h->nx || cy >= h->ny ? 0.0f : h->danger[cy * h->nx + cx];
        }
    if (gx) *gx = ((v[0][1] - v[0][0]) * (1.0f - ty) + (v[1][1] - v[1][0]) * ty) / h->cell;
    if (gy) *gy = ((v[1][0] - v[0][0]) * (1.0f - tx) + (v[1][1] - v[0][1]) * tx) / h->cell;
    return (v[0][0] * (1.0f - tx) + v[0][1] * tx) * (1.0f - ty) + (v[1][0] * (1.0f - tx) + v[1][1] * tx) * ty;
}
