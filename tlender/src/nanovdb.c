// NanoVDB files (nanovdb.h): the grid buffer built from a VolumeGrid's leaves (breadth first: grid, tree, root and its
// tiles, upper nodes, lower nodes, leaves), the file around it, and the reader of the same layout.
#include "nanovdb.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#define NANO_MAGIC_GRID 0x314244566f6e614eull // "NanoVDB1"
#define NANO_MAGIC_FILE 0x324244566f6e614eull // "NanoVDB2"
#define NANO_MAGIC_OLD 0x304244566f6e614eull  // "NanoVDB0" (older files: grid and file)
#define NANO_VERSION ((32u << 21) | (11u << 10) | 0u) // 32.11.0
#define NANO_GRID_SIZE 672
#define NANO_TREE_SIZE 64
#define NANO_TYPE_FLOAT 1u
#define NANO_TYPE_VEC3F 6u
#define NANO_FLAG_BBOX (1u << 1)
#define NANO_FLAG_MINMAX (1u << 2)
#define NANO_FLAG_AVERAGE (1u << 3)
#define NANO_FLAG_STDDEV (1u << 4)
#define NANO_FLAG_BREADTH_FIRST (1u << 5)

static size_t align32(size_t n) { return (n + 31) & ~(size_t)31; }

// The node layouts of a value of `c` floats (1: Float, 3: Vec3f).
typedef struct Layout {
    size_t value;           // bytes of a value
    size_t root, tile;      // RootData, root tile
    size_t up_table, up_size, up_entry; // upper node: table offset, size, table entry
    size_t lo_table, lo_size, lo_entry;
    size_t leaf_values, leaf_size;
} Layout;

static Layout layout_of(int c) {
    Layout L;
    L.value = 4 * (size_t)c;
    L.root = align32(28 + 3 * L.value + 8);
    L.tile = align32(20 + L.value);
    size_t entry = L.value <= 8 ? 8 : 16; // the Tile union of a value and a 64-bit child offset
    L.up_entry = L.lo_entry = entry;
    L.up_table = align32(32 + 2 * 4096 + 2 * L.value + 8);
    L.up_size = align32(L.up_table + 32768 * entry);
    L.lo_table = align32(32 + 2 * 512 + 2 * L.value + 8);
    L.lo_size = align32(L.lo_table + 4096 * entry);
    L.leaf_values = align32(80 + 2 * L.value + 8);
    L.leaf_size = align32(L.leaf_values + 512 * L.value);
    return L;
}

static void put32(uint8_t* b, size_t at, uint32_t v) { memcpy(b + at, &v, 4); }
static void put64(uint8_t* b, size_t at, uint64_t v) { memcpy(b + at, &v, 8); }
static void putf(uint8_t* b, size_t at, float v) { memcpy(b + at, &v, 4); }
static void putd(uint8_t* b, size_t at, double v) { memcpy(b + at, &v, 8); }
static uint32_t get32(const uint8_t* b, size_t at) { uint32_t v; memcpy(&v, b + at, 4); return v; }
static uint64_t get64(const uint8_t* b, size_t at) { uint64_t v; memcpy(&v, b + at, 8); return v; }
static float getf(const uint8_t* b, size_t at) { float v; memcpy(&v, b + at, 4); return v; }
static double getd(const uint8_t* b, size_t at) { double v; memcpy(&v, b + at, 8); return v; }

static void set_bit(uint8_t* b, size_t mask_at, uint32_t n) { b[mask_at + (n >> 3)] |= (uint8_t)(1u << (n & 7)); }
static bool get_bit(const uint8_t* b, size_t mask_at, uint32_t n) { return (b[mask_at + (n >> 3)] >> (n & 7)) & 1; }

// The root key of a coordinate (NanoVDB's single 64-bit key: z, y, x in 21 bits each, after the upper node's 12 bits)
static uint64_t root_key(const int32_t o[3]) {
    return (uint64_t)((uint32_t)o[2] >> 12) | ((uint64_t)((uint32_t)o[1] >> 12) << 21) | ((uint64_t)((uint32_t)o[0] >> 12) << 42);
}
static uint32_t upper_index(const int32_t o[3]) {
    return (((uint32_t)o[0] & 4095u) >> 7) << 10 | (((uint32_t)o[1] & 4095u) >> 7) << 5 | (((uint32_t)o[2] & 4095u) >> 7);
}
static uint32_t lower_index(const int32_t o[3]) {
    return (((uint32_t)o[0] & 127u) >> 3) << 8 | (((uint32_t)o[1] & 127u) >> 3) << 4 | (((uint32_t)o[2] & 127u) >> 3);
}

typedef struct LeafRef {
    const VolumeLeaf* leaf;
    uint64_t rk;
    uint32_t nu, nl;
    int up, lo;           // the upper and lower node it goes under
} LeafRef;

static int cmp_leaf(const void* a, const void* b) {
    const LeafRef* x = a;
    const LeafRef* y = b;
    if (x->rk != y->rk) return x->rk < y->rk ? -1 : 1;
    if (x->nu != y->nu) return x->nu < y->nu ? -1 : 1;
    return x->nl < y->nl ? -1 : x->nl > y->nl;
}

typedef struct Stats {  // of float values (min, max, count, sum, sum of squares)
    double mn, mx, n, s, s2;
} Stats;

static void stats_add(Stats* a, const Stats* b) {
    if (!b->n) return;
    if (!a->n || b->mn < a->mn) a->mn = b->mn;
    if (!a->n || b->mx > a->mx) a->mx = b->mx;
    a->n += b->n, a->s += b->s, a->s2 += b->s2;
}

static void stats_put(uint8_t* b, size_t at, const Stats* st, int c) {
    if (c != 1 || !st->n) return;
    double avg = st->s / st->n, var = st->s2 / st->n - avg * avg;
    putf(b, at, (float)st->mn);
    putf(b, at + 4, (float)st->mx);
    putf(b, at + 8, (float)avg);
    putf(b, at + 12, (float)sqrt(var > 0 ? var : 0));
}

static void put_value(uint8_t* b, size_t at, const float* v, int c) {
    for (int k = 0; k < c; k++) putf(b, at + 4 * (size_t)k, v[k]);
}

uint8_t* nanovdb_grid_buffer(const VolumeGrid* g, size_t* size) {
    int c = volume_grid_components(g);
    if (c != 1 && c != 3) return NULL;
    Layout L = layout_of(c);
    LeafRef* lr = malloc(sizeof *lr * (size_t)(g->leaf_count ? g->leaf_count : 1));
    if (!lr) return NULL;
    int n = 0;
    for (int i = 0; i < g->leaf_count; i++) {
        const VolumeLeaf* f = &g->leaves[i];
        bool any = false;
        for (int w = 0; w < VG_LEAF_VOXELS / 64 && !any; w++) any = f->active[w] != 0;
        if (!any) continue;
        lr[n].leaf = f;
        lr[n].rk = root_key(f->origin);
        lr[n].nu = upper_index(f->origin);
        lr[n].nl = lower_index(f->origin);
        n++;
    }
    if (!n) {
        free(lr);
        return NULL;
    }
    qsort(lr, (size_t)n, sizeof *lr, cmp_leaf);
    int nup = 0, nlo = 0;
    for (int i = 0; i < n; i++) {
        bool new_up = i == 0 || lr[i].rk != lr[i - 1].rk;
        bool new_lo = new_up || lr[i].nu != lr[i - 1].nu;
        if (new_up) nup++;
        if (new_lo) nlo++;
        lr[i].up = nup - 1;
        lr[i].lo = nlo - 1;
    }
    size_t root_at = NANO_GRID_SIZE + NANO_TREE_SIZE;
    size_t up_at = align32(root_at + L.root + (size_t)nup * L.tile);
    size_t lo_at = up_at + (size_t)nup * L.up_size;
    size_t leaf_at = lo_at + (size_t)nlo * L.lo_size;
    size_t total = leaf_at + (size_t)n * L.leaf_size;
    uint8_t* b = calloc(1, total);
    Stats* sup = calloc((size_t)nup, sizeof *sup);
    Stats* slo = calloc((size_t)nlo, sizeof *slo);
    int32_t (*bup)[6] = malloc(sizeof *bup * (size_t)nup);
    int32_t (*blo)[6] = malloc(sizeof *blo * (size_t)nlo);
    if (!b || !sup || !slo || !bup || !blo) {
        free(b), free(sup), free(slo), free(bup), free(blo), free(lr);
        return NULL;
    }
    for (int i = 0; i < nup; i++) bup[i][0] = bup[i][1] = bup[i][2] = INT32_MAX, bup[i][3] = bup[i][4] = bup[i][5] = INT32_MIN;
    for (int i = 0; i < nlo; i++) blo[i][0] = blo[i][1] = blo[i][2] = INT32_MAX, blo[i][3] = blo[i][4] = blo[i][5] = INT32_MIN;
    const float* bg = g->background;
    // Upper and lower nodes: every table entry the background first
    for (int u = 0; u < nup; u++)
        for (uint32_t e = 0; e < 32768; e++) put_value(b, up_at + (size_t)u * L.up_size + L.up_table + e * L.up_entry, bg, c);
    for (int l = 0; l < nlo; l++)
        for (uint32_t e = 0; e < 4096; e++) put_value(b, lo_at + (size_t)l * L.lo_size + L.lo_table + e * L.lo_entry, bg, c);
    Stats sroot = { 0 };
    int32_t gb[6] = { INT32_MAX, INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN, INT32_MIN };
    uint64_t voxels = 0;
    for (int i = 0; i < n; i++) {
        const VolumeLeaf* f = lr[i].leaf;
        size_t at = leaf_at + (size_t)i * L.leaf_size;
        int32_t lb[6] = { INT32_MAX, INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN, INT32_MIN };
        Stats st = { 0 };
        for (int z = 0; z < 8; z++)
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++) {
                    int o = x + 8 * (y + 8 * z);           // Tlender: x fastest
                    uint32_t no = (uint32_t)(x << 6 | y << 3 | z); // NanoVDB: z fastest
                    const float* v = f->values + (size_t)o * c;
                    put_value(b, at + L.leaf_values + no * L.value, v, c);
                    if (!((f->active[o >> 6] >> (o & 63)) & 1)) continue;
                    set_bit(b, at + 16, no);
                    int32_t p[3] = { f->origin[0] + x, f->origin[1] + y, f->origin[2] + z };
                    for (int a = 0; a < 3; a++) {
                        if (p[a] < lb[a]) lb[a] = p[a];
                        if (p[a] > lb[3 + a]) lb[3 + a] = p[a];
                    }
                    if (c == 1) {
                        Stats one = { v[0], v[0], 1, v[0], (double)v[0] * v[0] };
                        stats_add(&st, &one);
                    }
                    voxels++;
                }
        put32(b, at, (uint32_t)lb[0]), put32(b, at + 4, (uint32_t)lb[1]), put32(b, at + 8, (uint32_t)lb[2]);
        for (int a = 0; a < 3; a++) b[at + 12 + (size_t)a] = (uint8_t)(lb[3 + a] - lb[a]);
        b[at + 15] = 2; // the bounding box is set
        stats_put(b, at + 80, &st, c);
        // under its lower node
        size_t lat = lo_at + (size_t)lr[i].lo * L.lo_size;
        set_bit(b, lat + 32 + 512, lr[i].nl);
        put64(b, lat + L.lo_table + lr[i].nl * L.lo_entry, (uint64_t)((int64_t)at - (int64_t)lat));
        stats_add(&slo[lr[i].lo], &st);
        for (int a = 0; a < 3; a++) {
            if (lb[a] < blo[lr[i].lo][a]) blo[lr[i].lo][a] = lb[a];
            if (lb[3 + a] > blo[lr[i].lo][3 + a]) blo[lr[i].lo][3 + a] = lb[3 + a];
        }
        // the lower node under its upper node (once)
        if (i == 0 || lr[i].lo != lr[i - 1].lo) {
            size_t uat = up_at + (size_t)lr[i].up * L.up_size;
            set_bit(b, uat + 32 + 4096, lr[i].nu);
            put64(b, uat + L.up_table + lr[i].nu * L.up_entry, (uint64_t)((int64_t)lat - (int64_t)uat));
        }
    }
    for (int l = 0, i = 0; l < nlo; l++) {
        size_t lat = lo_at + (size_t)l * L.lo_size;
        for (int a = 0; a < 6; a++) put32(b, lat + 4 * (size_t)a, (uint32_t)blo[l][a]);
        put64(b, lat + 24, 2);
        stats_put(b, lat + 32 + 1024, &slo[l], c);
        while (i < n && lr[i].lo == l) i++;
        int u = lr[i - 1].up;
        stats_add(&sup[u], &slo[l]);
        for (int a = 0; a < 3; a++) {
            if (blo[l][a] < bup[u][a]) bup[u][a] = blo[l][a];
            if (blo[l][3 + a] > bup[u][3 + a]) bup[u][3 + a] = blo[l][3 + a];
        }
    }
    // Root: the tiles, one per upper node, sorted by key (as the leaves were)
    for (int u = 0, i = 0; u < nup; u++) {
        size_t uat = up_at + (size_t)u * L.up_size;
        for (int a = 0; a < 6; a++) put32(b, uat + 4 * (size_t)a, (uint32_t)bup[u][a]);
        put64(b, uat + 24, 2);
        stats_put(b, uat + 32 + 8192, &sup[u], c);
        stats_add(&sroot, &sup[u]);
        for (int a = 0; a < 3; a++) {
            if (bup[u][a] < gb[a]) gb[a] = bup[u][a];
            if (bup[u][3 + a] > gb[3 + a]) gb[3 + a] = bup[u][3 + a];
        }
        while (i < n && lr[i].up != u) i++;
        size_t tat = root_at + L.root + (size_t)u * L.tile;
        put64(b, tat, lr[i].rk);
        put64(b, tat + 8, (uint64_t)((int64_t)uat - (int64_t)root_at));
        put32(b, tat + 16, 0);
        put_value(b, tat + 20, bg, c);
    }
    for (int a = 0; a < 6; a++) put32(b, root_at + 4 * (size_t)a, (uint32_t)gb[a]);
    put32(b, root_at + 24, (uint32_t)nup);
    put_value(b, root_at + 28, bg, c);
    if (c == 1) {
        double avg = sroot.n ? sroot.s / sroot.n : 0, var = sroot.n ? sroot.s2 / sroot.n - avg * avg : 0;
        putf(b, root_at + 32, (float)sroot.mn);
        putf(b, root_at + 36, (float)sroot.mx);
        putf(b, root_at + 40, (float)avg);
        putf(b, root_at + 44, (float)sqrt(var > 0 ? var : 0));
    }
    // Tree
    size_t t = NANO_GRID_SIZE;
    put64(b, t, (uint64_t)(leaf_at - t));
    put64(b, t + 8, (uint64_t)(lo_at - t));
    put64(b, t + 16, (uint64_t)(up_at - t));
    put64(b, t + 24, (uint64_t)(root_at - t));
    put32(b, t + 32, (uint32_t)n), put32(b, t + 36, (uint32_t)nlo), put32(b, t + 40, (uint32_t)nup);
    put64(b, t + 56, voxels);
    // Grid
    put64(b, 0, NANO_MAGIC_GRID);
    put64(b, 8, ~0ull); // no checksum
    put32(b, 16, NANO_VERSION);
    put32(b, 20, NANO_FLAG_BBOX | NANO_FLAG_BREADTH_FIRST | (c == 1 ? NANO_FLAG_MINMAX | NANO_FLAG_AVERAGE | NANO_FLAG_STDDEV : 0));
    put32(b, 24, 0), put32(b, 28, 1);
    put64(b, 32, total);
    snprintf((char*)b + 40, 256, "%s", g->name);
    // Map: index -> world, row-major (world_i = sum_j M_ij ijk_j + t_i), floats then doubles; and the inverse
    mat4 inv;
    if (!mat4_inverse(g->xform, &inv)) inv = mat4_identity();
    size_t m = 296;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            putf(b, m + 4 * (size_t)(3 * i + j), g->xform.m[j * 4 + i]);
            putf(b, m + 36 + 4 * (size_t)(3 * i + j), inv.m[j * 4 + i]);
            putd(b, m + 88 + 8 * (size_t)(3 * i + j), g->xform.m[j * 4 + i]);
            putd(b, m + 160 + 8 * (size_t)(3 * i + j), inv.m[j * 4 + i]);
        }
    for (int i = 0; i < 3; i++) putf(b, m + 72 + 4 * (size_t)i, g->xform.m[12 + i]), putd(b, m + 232 + 8 * (size_t)i, g->xform.m[12 + i]);
    putf(b, m + 84, 1.0f), putd(b, m + 256, 1.0);
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (int k = 0; k < 8; k++) {
        vec3 p = v3((float)(k & 1 ? gb[3] + 1 : gb[0]), (float)(k & 2 ? gb[4] + 1 : gb[1]), (float)(k & 4 ? gb[5] + 1 : gb[2]));
        vec3 w = mat4_mul_point(g->xform, p);
        lo = v3(fminf(lo.x, w.x), fminf(lo.y, w.y), fminf(lo.z, w.z));
        hi = v3(fmaxf(hi.x, w.x), fmaxf(hi.y, w.y), fmaxf(hi.z, w.z));
    }
    putd(b, 560, lo.x), putd(b, 568, lo.y), putd(b, 576, lo.z), putd(b, 584, hi.x), putd(b, 592, hi.y), putd(b, 600, hi.z);
    for (int a = 0; a < 3; a++)
        putd(b, 608 + 8 * (size_t)a, sqrt((double)g->xform.m[a * 4] * g->xform.m[a * 4] + (double)g->xform.m[a * 4 + 1] * g->xform.m[a * 4 + 1] +
                                          (double)g->xform.m[a * 4 + 2] * g->xform.m[a * 4 + 2]));
    uint32_t cls = g->grid_class == VG_CLASS_LEVEL_SET ? 1 : g->grid_class == VG_CLASS_FOG ? 2 : g->grid_class == VG_CLASS_STAGGERED ? 3 : 0;
    put32(b, 632, cls);
    put32(b, 636, c == 1 ? NANO_TYPE_FLOAT : NANO_TYPE_VEC3F);
    free(sup), free(slo), free(bup), free(blo), free(lr);
    *size = total;
    return b;
}

static uint64_t name_hash(const char* s) {
    uint64_t h = 0;
    for (; *s; s++) {
        uint64_t overflow = h >> 56;
        h *= 67;
        h += (uint64_t)(uint8_t)*s + overflow;
    }
    return h;
}

bool nanovdb_write(const char* path, const VolumeGridSet* set, char* err, int cap) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        if (err && cap) snprintf(err, (size_t)cap, TR("Não foi possível gravar %s"), path);
        return false;
    }
    bool ok = true;
    int written = 0;
    for (int gi = 0; ok && gi < set->count; gi++) {
        const VolumeGrid* g = &set->grids[gi];
        size_t size;
        uint8_t* buf = nanovdb_grid_buffer(g, &size);
        if (!buf) continue; // empty or unsupported
        uint8_t hdr[16] = { 0 }, meta[176] = { 0 };
        put64(hdr, 0, NANO_MAGIC_FILE);
        put32(hdr, 8, NANO_VERSION);
        uint16_t one = 1, codec = 0;
        memcpy(hdr + 12, &one, 2);
        memcpy(hdr + 14, &codec, 2);
        uint32_t name_size = (uint32_t)strlen(g->name) + 1;
        put64(meta, 0, size);
        put64(meta, 8, size);
        put64(meta, 16, name_hash(g->name));
        put64(meta, 24, get64(buf, NANO_GRID_SIZE + 56));
        put32(meta, 32, get32(buf, 636));
        put32(meta, 36, get32(buf, 632));
        memcpy(meta + 40, buf + 560, 48); // world bbox
        memcpy(meta + 88, buf + NANO_GRID_SIZE + NANO_TREE_SIZE, 24); // index bbox (the root's)
        memcpy(meta + 112, buf + 608, 24); // voxel size
        put32(meta, 136, name_size);
        put32(meta, 140, get32(buf, NANO_GRID_SIZE + 32));
        put32(meta, 144, get32(buf, NANO_GRID_SIZE + 36));
        put32(meta, 148, get32(buf, NANO_GRID_SIZE + 40));
        put32(meta, 152, 1);
        put32(meta, 172, NANO_VERSION);
        ok = fwrite(hdr, 1, 16, f) == 16 && fwrite(meta, 1, 176, f) == 176 && fwrite(g->name, 1, name_size, f) == name_size &&
             fwrite(buf, 1, size, f) == size;
        free(buf);
        written++;
    }
    if (fclose(f) != 0) ok = false;
    if (ok && !written) {
        if (err && cap) snprintf(err, (size_t)cap, "%s", TR("Nada para exportar neste quadro"));
        ok = false;
    }
    if (!ok || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        if (err && cap && !err[0]) snprintf(err, (size_t)cap, TR("Não foi possível gravar %s"), path);
        return false;
    }
    return true;
}

// --- Reader ---------------------------------------------------------------------------------------------------------

static void read_leaf(VolumeGrid* g, const uint8_t* b, size_t at, const Layout* L, int c) {
    int32_t o[3] = { (int32_t)get32(b, at) & ~7, (int32_t)get32(b, at + 4) & ~7, (int32_t)get32(b, at + 8) & ~7 };
    VolumeLeaf* f = volume_grid_touch_leaf(g, o[0], o[1], o[2]);
    if (!f) return;
    for (uint32_t no = 0; no < 512; no++) {
        int x = (int)(no >> 6), y = (int)((no >> 3) & 7), z = (int)(no & 7);
        int idx = x + 8 * (y + 8 * z);
        for (int k = 0; k < c; k++) f->values[(size_t)idx * c + k] = getf(b, at + L->leaf_values + no * L->value + 4 * (size_t)k);
        if (get_bit(b, at + 16, no)) f->active[idx >> 6] |= 1ull << (idx & 63);
    }
}

static bool read_grid(const uint8_t* b, size_t size, VolumeGridSet* out) {
    if (size < NANO_GRID_SIZE + NANO_TREE_SIZE) return false;
    uint64_t magic = get64(b, 0);
    if (magic != NANO_MAGIC_GRID && magic != NANO_MAGIC_OLD) return false;
    uint32_t type = get32(b, 636);
    int c = type == NANO_TYPE_FLOAT ? 1 : type == NANO_TYPE_VEC3F ? 3 : 0;
    if (!c) return true; // another type: skipped
    Layout L = layout_of(c);
    char name[VG_NAME_LEN];
    snprintf(name, sizeof name, "%.*s", VG_NAME_LEN - 1, (const char*)b + 40);
    VolumeGrid* g = volume_set_add(out, name, c == 1 ? VG_FLOAT : VG_VEC3, 1.0f);
    if (!g) return false;
    mat4 x = mat4_identity();
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) x.m[j * 4 + i] = (float)getd(b, 296 + 88 + 8 * (size_t)(3 * i + j));
        x.m[12 + i] = (float)getd(b, 296 + 232 + 8 * (size_t)i);
    }
    g->xform = x;
    uint32_t cls = get32(b, 632);
    g->grid_class = cls == 1 ? VG_CLASS_LEVEL_SET : cls == 2 ? VG_CLASS_FOG : cls == 3 ? VG_CLASS_STAGGERED : VG_CLASS_UNKNOWN;
    size_t t = NANO_GRID_SIZE;
    size_t root = t + get64(b, t + 24);
    if (root + L.root > size) return false;
    for (int k = 0; k < c; k++) g->background[k] = getf(b, root + 28 + 4 * (size_t)k);
    uint32_t tiles = get32(b, root + 24);
    for (uint32_t ti = 0; ti < tiles; ti++) {
        size_t tat = root + L.root + (size_t)ti * L.tile;
        if (tat + L.tile > size) return false;
        int64_t child = (int64_t)get64(b, tat + 8);
        if (!child) continue; // a constant tile
        size_t up = (size_t)((int64_t)root + child);
        if (up + L.up_size > size) return false;
        for (uint32_t nu = 0; nu < 32768; nu++) {
            if (!get_bit(b, up + 32 + 4096, nu)) continue;
            size_t lo = (size_t)((int64_t)up + (int64_t)get64(b, up + L.up_table + nu * L.up_entry));
            if (lo + L.lo_size > size) return false;
            for (uint32_t nl = 0; nl < 4096; nl++) {
                if (!get_bit(b, lo + 32 + 512, nl)) continue;
                size_t lf = (size_t)((int64_t)lo + (int64_t)get64(b, lo + L.lo_table + nl * L.lo_entry));
                if (lf + L.leaf_size > size) return false;
                read_leaf(g, b, lf, &L, c);
            }
        }
    }
    return true;
}

bool nanovdb_read(const char* path, VolumeGridSet* out, char* err, int cap) {
    memset(out, 0, sizeof *out);
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        if (err && cap) snprintf(err, (size_t)cap, TR("Não foi possível abrir %s"), path);
        return false;
    }
    bool ok = true;
    for (;;) {
        uint8_t hdr[16];
        size_t got = fread(hdr, 1, 16, f);
        if (got == 0) break;
        uint64_t magic = got == 16 ? get64(hdr, 0) : 0;
        uint16_t count, codec;
        memcpy(&count, hdr + 12, 2);
        memcpy(&codec, hdr + 14, 2);
        if ((magic != NANO_MAGIC_FILE && magic != NANO_MAGIC_OLD) || codec != 0 || count == 0 || count > 1024) {
            if (err && cap) snprintf(err, (size_t)cap, "%s", codec ? TR("NanoVDB comprimido não é lido.") : TR("O arquivo não é NanoVDB."));
            ok = false;
            break;
        }
        uint64_t sizes[1024];
        for (int i = 0; ok && i < count; i++) {
            uint8_t meta[176];
            ok = fread(meta, 1, 176, f) == 176;
            uint32_t ns = ok ? get32(meta, 136) : 0;
            sizes[i] = ok ? get64(meta, 0) : 0;
            ok = ok && ns < 1 << 16 && fseek(f, (long)ns, SEEK_CUR) == 0 && sizes[i] < (1ull << 34);
        }
        for (int i = 0; ok && i < count; i++) {
            uint8_t* b = malloc((size_t)sizes[i] + 1);
            ok = b && fread(b, 1, (size_t)sizes[i], f) == sizes[i] && read_grid(b, (size_t)sizes[i], out);
            free(b);
        }
        if (!ok) {
            if (err && cap && !err[0]) snprintf(err, (size_t)cap, "%s", TR("NanoVDB danificado."));
            break;
        }
    }
    fclose(f);
    if (!ok) volume_set_free(out);
    return ok;
}
