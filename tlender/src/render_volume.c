// Volume objects in the renders (render_volume.h).
#include "render_volume.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/kernel_grid.h"
#include "scene.h"
#include "volume_object.h"

int kgrid_name_id(const char* name) {
    static const struct {
        const char* name;
        int id;
    } std[] = { { "density", KGRID_ID_DENSITY }, { "temperature", KGRID_ID_TEMPERATURE }, { "heat", KGRID_ID_TEMPERATURE },
                { "flame", KGRID_ID_FLAME },     { "flames", KGRID_ID_FLAME }, { "color", KGRID_ID_COLOR },             { "fuel", KGRID_ID_FUEL },
                { "velocity", KGRID_ID_VELOCITY }, { "vel", KGRID_ID_VELOCITY } };
    for (size_t i = 0; i < sizeof std / sizeof *std; i++)
        if (strcmp(std[i].name, name) == 0) return std[i].id;
    uint32_t h = 2166136261u;
    for (const char* p = name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return (int)(h | 0x80000000u);
}

static void put_int(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }
static int get_int(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}

static int floor_div8(int v) { return v >= 0 ? v / 8 : -((-v + 7) / 8); }

static bool leaf_used(const VolumeGrid* g, const VolumeLeaf* l, int nc) {
    for (int w = 0; w < VG_LEAF_VOXELS / 64; w++)
        if (l->active[w]) return true;
    for (int v = 0; v < VG_LEAF_VOXELS * nc; v++)
        if (l->values[v] != g->background[v % nc]) return true;
    return false;
}

// Where a grid's bricks (8^3 voxels) go in the render's table: one table over the box of the used bricks, or, when that box
// is mostly empty (bricks scattered far apart: the table took gigabytes and seconds before), a table over blocks of 8^3
// bricks pointing to tables of 512 bricks (KGRID_LEVELS). Past RV_MAX_CELLS even the blocks' table is refused.
#define RV_MAX_CELLS (1u << 25)
typedef struct GridLayout {
    int used;          // bricks with values
    int lo[3], dim[3]; // the table's box (bricks, or blocks of 8^3 bricks)
    bool two;          // the two-level table
    int nsub;          // blocks with bricks (two-level)
    size_t table_ints; // the table(s)
} GridLayout;

static int cmp_u64(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : x > y;
}

static bool grid_layout(const VolumeGrid* g, int nc, GridLayout* L) {
    memset(L, 0, sizeof *L);
    int lo[3] = { 0, 0, 0 }, hi[3] = { 0, 0, 0 };
    for (int l = 0; l < g->leaf_count; l++) {
        if (!leaf_used(g, &g->leaves[l], nc)) continue;
        for (int a = 0; a < 3; a++) {
            int b = floor_div8(g->leaves[l].origin[a]);
            if (!L->used || b < lo[a]) lo[a] = b;
            if (!L->used || b > hi[a]) hi[a] = b;
        }
        L->used++;
    }
    if (!L->used) return false;
    double cells = 1.0;
    for (int a = 0; a < 3; a++) cells *= (double)hi[a] - (double)lo[a] + 1.0;
    // dense while it is small or not much emptier than the bricks themselves (one lookup less in the kernel)
    if (cells <= (double)(1u << 22) || cells <= 64.0 * L->used) {
        if (cells > (double)RV_MAX_CELLS) goto too_big;
        for (int a = 0; a < 3; a++) L->lo[a] = lo[a], L->dim[a] = hi[a] - lo[a] + 1;
        L->table_ints = (size_t)cells;
        return true;
    }
    double blocks = 1.0;
    for (int a = 0; a < 3; a++) {
        L->lo[a] = floor_div8(lo[a]);
        L->dim[a] = floor_div8(hi[a]) - L->lo[a] + 1;
        blocks *= L->dim[a];
    }
    if (blocks > (double)RV_MAX_CELLS) goto too_big;
    uint64_t* keys = malloc(sizeof(uint64_t) * (size_t)L->used);
    if (!keys) return false;
    int n = 0;
    for (int l = 0; l < g->leaf_count; l++) {
        if (!leaf_used(g, &g->leaves[l], nc)) continue;
        uint64_t k = 0;
        for (int a = 0; a < 3; a++) k = k * (uint64_t)L->dim[a] + (uint64_t)(floor_div8(floor_div8(g->leaves[l].origin[a])) - L->lo[a]);
        keys[n++] = k;
    }
    qsort(keys, (size_t)n, sizeof *keys, cmp_u64);
    for (int i = 0; i < n; i++)
        if (i == 0 || keys[i] != keys[i - 1]) L->nsub++;
    free(keys);
    L->two = true;
    L->table_ints = (size_t)blocks + (size_t)L->nsub * 512;
    return true;
too_big:
    fprintf(stderr, "[Tlender] grade de volume '%s' espalhada demais para o render (%.0f blocos): ignorada\n", g->name, cells);
    L->used = 0;
    return false;
}

// The largest velocity of a vec3 grid (its units per second).
static float grid_max_speed(const VolumeGrid* g) {
    float m2 = 0.0f;
    for (int l = 0; l < g->leaf_count; l++) {
        const float* v = g->leaves[l].values;
        for (int c = 0; c < VG_LEAF_VOXELS; c++) {
            float d = v[c * 3] * v[c * 3] + v[c * 3 + 1] * v[c * 3 + 1] + v[c * 3 + 2] * v[c * 3 + 2];
            if (d > m2) m2 = d;
        }
    }
    return sqrtf(m2);
}

bool render_volumes_build(Scene* s, RenderVolumes* out, float motion_seconds) {
    memset(out, 0, sizeof *out);
    // the sizes first
    int nobj = 0, ngrids = 0;
    size_t floats = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_VOLUME || !object_renders(o)) continue;
        const VolumeGridSet* set = volume_object_grids(s, i);
        if (!set || !set->count) continue;
        nobj++;
        for (int k = 0; k < set->count; k++) {
            const VolumeGrid* g = &set->grids[k];
            int nc = volume_grid_components(g);
            GridLayout L;
            if (!grid_layout(g, nc, &L)) continue;
            ngrids++;
            floats += KGRID_SIZE + L.table_ints + (size_t)L.used * VG_LEAF_VOXELS * nc;
        }
    }
    if (!nobj) return true;
    out->obj = calloc((size_t)nobj, sizeof *out->obj);
    out->data = calloc(floats ? floats : 1, sizeof(float));
    if (!out->obj || !out->data || floats > 0x7fffffffu) {
        render_volumes_free(out);
        return false;
    }
    out->grids = ngrids;
    size_t at = (size_t)ngrids * KGRID_SIZE; // tables and data after the records
    int gi = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_VOLUME || !object_renders(o)) continue;
        const VolumeGridSet* set = volume_object_grids(s, i);
        if (!set || !set->count) continue;
        RenderVolumeObject* rv = &out->obj[out->count++];
        rv->object = i;
        rv->first_grid = gi;
        mat4 model = object_matrix(o);
        bool any_box = false;
        for (int k = 0; k < set->count; k++) {
            const VolumeGrid* g = &set->grids[k];
            int nc = volume_grid_components(g);
            GridLayout L;
            if (!grid_layout(g, nc, &L)) continue;
            float* r = out->data + (size_t)gi * KGRID_SIZE;
            mat4 i2w = mat4_mul(model, g->xform), w2i;
            if (!mat4_inverse(i2w, &w2i)) w2i = mat4_identity();
            for (int row = 0; row < 3; row++)
                for (int c = 0; c < 4; c++) r[KGRID_W2I + row * 4 + c] = w2i.m[c * 4 + row];
            const int* dim = L.dim;
            for (int a = 0; a < 3; a++) put_int(r, KGRID_ORIGIN + a, L.lo[a]), put_int(r, KGRID_DIM + a, dim[a]);
            size_t table = at, cells = (size_t)dim[0] * dim[1] * dim[2];
            size_t data = table + L.table_ints;
            put_int(r, KGRID_TABLE, (int)table);
            put_int(r, KGRID_DATA, (int)data);
            put_int(r, KGRID_COMPS, nc);
            put_int(r, KGRID_NAME, kgrid_name_id(g->name));
            put_int(r, KGRID_LEVELS, L.two ? 1 : 0);
            r[KGRID_BACKGROUND] = nc == 3 ? (g->background[0] + g->background[1] + g->background[2]) / 3.0f : g->background[0];
            for (size_t c = 0; c < L.table_ints; c++) put_int(out->data, (int)(table + c), -1);
            int slot = 0;
            size_t next_sub = cells; // the next table of 512 bricks (from the table), two-level
            for (int l = 0; l < g->leaf_count; l++) {
                const VolumeLeaf* lf = &g->leaves[l];
                if (!leaf_used(g, lf, nc)) continue;
                int b[3] = { floor_div8(lf->origin[0]), floor_div8(lf->origin[1]), floor_div8(lf->origin[2]) };
                size_t cell;
                if (L.two) {
                    int s[3] = { floor_div8(b[0]) - L.lo[0], floor_div8(b[1]) - L.lo[1], floor_div8(b[2]) - L.lo[2] };
                    size_t top = table + (size_t)s[0] + (size_t)dim[0] * ((size_t)s[1] + (size_t)dim[1] * s[2]);
                    int sub = get_int(out->data, (int)top);
                    if (sub < 0) {
                        sub = (int)next_sub;
                        next_sub += 512;
                        put_int(out->data, (int)top, sub);
                    }
                    cell = table + (size_t)sub + (size_t)(b[0] & 7) + 8 * ((size_t)(b[1] & 7) + 8 * (size_t)(b[2] & 7));
                } else {
                    for (int a = 0; a < 3; a++) b[a] -= L.lo[a];
                    cell = table + (size_t)b[0] + (size_t)dim[0] * ((size_t)b[1] + (size_t)dim[1] * b[2]);
                }
                put_int(out->data, (int)cell, slot);
                memcpy(out->data + data + (size_t)slot * VG_LEAF_VOXELS * nc, lf->values, sizeof(float) * VG_LEAF_VOXELS * nc);
                slot++;
            }
            at = data + (size_t)slot * VG_LEAF_VOXELS * nc;
            // the box: the active bounds in the object's space, half a voxel out
            vec3 bl, bh;
            if (volume_grid_world_bounds(g, &bl, &bh)) {
                vec3 hv = v3_scale(v3(fabsf(g->xform.m[0]) + fabsf(g->xform.m[4]) + fabsf(g->xform.m[8]),
                                      fabsf(g->xform.m[1]) + fabsf(g->xform.m[5]) + fabsf(g->xform.m[9]),
                                      fabsf(g->xform.m[2]) + fabsf(g->xform.m[6]) + fabsf(g->xform.m[10])),
                                   0.5f); // the voxels' extent (Cycles' volume bounds)
                bl = v3_sub(bl, hv), bh = v3_add(bh, hv);
                if (!any_box) rv->lo = bl, rv->hi = bh;
                else rv->lo = v3_min(rv->lo, bl), rv->hi = v3_max(rv->hi, bh);
                any_box = true;
            }
            float vx = fminf(v3_len(mat4_mul_dir(i2w, v3(1, 0, 0))),
                             fminf(v3_len(mat4_mul_dir(i2w, v3(0, 1, 0))), v3_len(mat4_mul_dir(i2w, v3(0, 0, 1)))));
            if (rv->voxel <= 0.0f || vx < rv->voxel) rv->voxel = vx;
            if (out->min_voxel <= 0.0f || vx < out->min_voxel) out->min_voxel = vx;
            gi++;
            rv->grid_count++;
        }
        const VolumeGrid* velg = motion_seconds > 0.0f && any_box ? volume_set_find(set, "velocity") : NULL;
        if (!velg && motion_seconds > 0.0f && any_box) velg = volume_set_find(set, "vel");
        if (velg && volume_grid_components(velg) == 3) { // S35: room for the gas over the shutter
            float pad = grid_max_speed(velg) * motion_seconds;
            rv->lo = v3_sub(rv->lo, v3(pad, pad, pad));
            rv->hi = v3_add(rv->hi, v3(pad, pad, pad));
        }
        if (!rv->grid_count || !any_box) out->count--;
    }
    out->floats = (uint32_t)at;
    return true;
}

void render_volumes_emit(const RenderVolumes* rv, float* f, uint32_t at) {
    if (!rv->floats) return;
    memcpy(f + at, rv->data, sizeof(float) * rv->floats);
    for (int g = 0; g < rv->grids; g++) {
        float* r = f + at + (size_t)g * KGRID_SIZE;
        put_int(r, KGRID_TABLE, get_int(r, KGRID_TABLE) + (int)at);
        put_int(r, KGRID_DATA, get_int(r, KGRID_DATA) + (int)at);
    }
}

void render_volumes_free(RenderVolumes* rv) {
    free(rv->obj);
    free(rv->data);
    memset(rv, 0, sizeof *rv);
}

void render_volume_box(const RenderVolumeObject* v, mat4 model, vec3 out[36]) {
    vec3 c[8];
    for (int i = 0; i < 8; i++)
        c[i] = mat4_mul_point(model, v3((i & 1) ? v->hi.x : v->lo.x, (i & 2) ? v->hi.y : v->lo.y, (i & 4) ? v->hi.z : v->lo.z));
    // two triangles per face, counter-clockwise seen from outside
    static const int f[12][3] = { { 0, 2, 1 }, { 1, 2, 3 }, { 4, 5, 6 }, { 5, 7, 6 }, { 0, 1, 4 }, { 1, 5, 4 },
                                  { 2, 6, 3 }, { 3, 6, 7 }, { 0, 4, 2 }, { 2, 4, 6 }, { 1, 3, 5 }, { 3, 7, 5 } };
    for (int t = 0; t < 12; t++)
        for (int k = 0; k < 3; k++) out[t * 3 + k] = c[f[t][k]];
}
