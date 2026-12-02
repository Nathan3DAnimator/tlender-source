// Crowds: the navmesh and its flow fields (crowd_internal.h). The walkable ground is a grid over the crowd's area: per
// cell the ground's height and slope (a ray down into the Ground object), blocked where it is too steep, where a wall
// rises between a step and a head above it (the walls' triangles clipped to the cell's column), in the repellers and
// the forbidden regions; neighbors join when the height between them is a step at most (no corner cutting). The
// clearance (meters to the nearest blocked cell, a chamfer distance transform) makes the cells near the walls cost
// more and the ones an agent can't fit in cost a lot. Each goal (a point with a radius, or a mesh's footprint) gets a
// flow field: the walking cost from every cell to it (Dijkstra over the 8 neighbors, the slope and the regions
// weighed in) and a direction per cell — straight at the goal where it is in sight (no grid zigzag), else down the
// field's gradient. Agents read the direction between the four cells around them (bilinear), so they flow smoothly
// around walls, up ramps and through doors to their goal.
#include "crowd_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "scene.h"

#define INF_DIST 1e30f
#define MAX_CELLS 4000000

static const int DX[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
static const int DY[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };

typedef struct Field {
    float* dist;        // cost to the goal (m), INF_DIST unreachable
    int8_t (*dir)[2];   // the way to walk (x 127), 0 0 at the goal
    vec3 pos;           // the goal's point (sight lines)
    int cx, cy;         // its cell (a moving goal: the field is made again when it changes)
    bool region;        // a footprint: no point to look at
    float radius;
} Field;

struct CrowdNav {
    int nx, ny;
    float cell, x0, y0;
    float* h;           // ground height per cell
    uint8_t* walk;      // 0 blocked, 1 walkable, 2 walkable but tight (an agent doesn't fit)
    uint8_t* link;      // bit k: the step to neighbor k is walkable
    float* cost;        // per cell (>= 1)
    float* cost0;       // S28a: the built cost, once an extra one was put over it (NULL: cost is the built one)
    float* clear;       // m to the nearest blocked cell
    uint8_t* goal_bits; // bit g: the cell is in goal g
    int ngoals;
    Field f[CROWD_MAX_GOALS];
    float step, radius;
    int walkable, blocked;
    double build_ms;
};

static inline int cidx(const CrowdNav* n, int x, int y) { return y * n->nx + x; }

void crowd_nav_free(CrowdNav* n) {
    if (!n) return;
    free(n->h), free(n->walk), free(n->link), free(n->cost), free(n->cost0), free(n->clear), free(n->goal_bits);
    for (int g = 0; g < n->ngoals; g++) free(n->f[g].dist), free(n->f[g].dir);
    free(n);
}

// --- Building --------------------------------------------------------------------------------------------------------

typedef struct HeightCtx {
    CrowdNav* n;
    const CrowdBvh* ground;
    float ground_z, top, cos_slope;
} HeightCtx;

static void height_row(void* arg, int y) {
    HeightCtx* x = arg;
    CrowdNav* n = x->n;
    for (int i = 0; i < n->nx; i++) {
        int c = cidx(n, i, y);
        float px = n->x0 + ((float)i + 0.5f) * n->cell, py = n->y0 + ((float)y + 0.5f) * n->cell;
        if (!x->ground || !x->ground->nnodes) {
            n->h[c] = x->ground_z;
            n->walk[c] = 1;
            continue;
        }
        vec3 nrm = v3(0, 0, 1);
        float span = x->top - x->ground->lo[2] + 2.0f;
        float t = crowd_bvh_ray(x->ground, v3(px, py, x->top), v3(0, 0, -1), span, &nrm);
        if (t >= span) {
            n->h[c] = x->ground_z;
            n->walk[c] = 0; // off the ground
            continue;
        }
        n->h[c] = x->top - t;
        n->walk[c] = fabsf(nrm.z) >= x->cos_slope ? 1 : 0;
    }
}

// The z range of a triangle inside the vertical column [x0, x1] x [y0, y1] (Sutherland-Hodgman against the 4 sides).
static bool clip_column(const float* t, float x0, float x1, float y0, float y1, float* zlo, float* zhi) {
    float a[12][3], b[12][3];
    int na = 3;
    for (int k = 0; k < 3; k++) a[k][0] = t[k * 3], a[k][1] = t[k * 3 + 1], a[k][2] = t[k * 3 + 2];
    for (int side = 0; side < 4 && na > 0; side++) {
        int axis = side / 2;
        float lim = side == 0 ? x0 : side == 1 ? x1 : side == 2 ? y0 : y1;
        float sg = (side & 1) ? -1.0f : 1.0f; // keep sg * (p - lim) >= 0
        int nb = 0;
        for (int i = 0; i < na && nb < 11; i++) {
            const float* p = a[i];
            const float* q = a[(i + 1) % na];
            float dp = sg * (p[axis] - lim), dq = sg * (q[axis] - lim);
            if (dp >= 0.0f) memcpy(b[nb++], p, sizeof b[0]);
            if ((dp >= 0.0f) != (dq >= 0.0f) && nb < 11) {
                float u = dp / (dp - dq);
                for (int k = 0; k < 3; k++) b[nb][k] = p[k] + (q[k] - p[k]) * u;
                nb++;
            }
        }
        memcpy(a, b, sizeof(float) * 3 * (size_t)nb);
        na = nb;
    }
    if (na == 0) return false;
    *zlo = 1e30f, *zhi = -1e30f;
    for (int i = 0; i < na; i++) *zlo = fminf(*zlo, a[i][2]), *zhi = fmaxf(*zhi, a[i][2]);
    return true;
}

static bool point_in_tri2(float px, float py, const float* t) {
    float d1 = (px - t[3]) * (t[1] - t[4]) - (t[0] - t[3]) * (py - t[4]);
    float d2 = (px - t[6]) * (t[4] - t[7]) - (t[3] - t[6]) * (py - t[7]);
    float d3 = (px - t[0]) * (t[7] - t[1]) - (t[6] - t[0]) * (py - t[1]);
    bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
    return !(neg && pos);
}

// The cells of an object's footprint (its mesh's triangles seen from above; an empty or a mesh without faces: its box).
static int footprint(CrowdNav* n, const Scene* s, int object, uint8_t* mark) {
    int count = 0;
    if (object < 0 || object >= s->object_count) return 0;
    CrowdBvh b;
    memset(&b, 0, sizeof b);
    crowd_bvh_add_object(s, object, &b);
    for (int t = 0; t < b.ntri; t++) {
        const float* tr = b.tri + (size_t)t * 9;
        float lx = fminf(tr[0], fminf(tr[3], tr[6])), hx = fmaxf(tr[0], fmaxf(tr[3], tr[6]));
        float ly = fminf(tr[1], fminf(tr[4], tr[7])), hy = fmaxf(tr[1], fmaxf(tr[4], tr[7]));
        int ix0 = (int)floorf((lx - n->x0) / n->cell), ix1 = (int)floorf((hx - n->x0) / n->cell);
        int iy0 = (int)floorf((ly - n->y0) / n->cell), iy1 = (int)floorf((hy - n->y0) / n->cell);
        if (ix0 < 0) ix0 = 0;
        if (iy0 < 0) iy0 = 0;
        if (ix1 >= n->nx) ix1 = n->nx - 1;
        if (iy1 >= n->ny) iy1 = n->ny - 1;
        for (int y = iy0; y <= iy1; y++)
            for (int x = ix0; x <= ix1; x++) {
                float px = n->x0 + ((float)x + 0.5f) * n->cell, py = n->y0 + ((float)y + 0.5f) * n->cell;
                int c = cidx(n, x, y);
                if (!mark[c] && point_in_tri2(px, py, tr)) mark[c] = 1, count++;
            }
    }
    crowd_bvh_free(&b);
    if (count) return count;
    vec3 lo, hi; // no faces: the object's box (an empty: its display size)
    const Object* o = &s->objects[object];
    object_world_bounds(s, o, &lo, &hi);
    if (hi.x - lo.x < 1e-3f) {
        vec3 c = object_world_pos(o);
        lo = v3(c.x - 1, c.y - 1, c.z), hi = v3(c.x + 1, c.y + 1, c.z);
    }
    for (int y = 0; y < n->ny; y++)
        for (int x = 0; x < n->nx; x++) {
            float px = n->x0 + ((float)x + 0.5f) * n->cell, py = n->y0 + ((float)y + 0.5f) * n->cell;
            if (px >= lo.x && px <= hi.x && py >= lo.y && py <= hi.y && !mark[cidx(n, x, y)]) mark[cidx(n, x, y)] = 1, count++;
        }
    return count;
}

// Chamfer distance transform: m from each cell to the nearest blocked one (the grid's border counts as blocked).
static void clearance(CrowdNav* n) {
    float d1 = n->cell, d2 = n->cell * 1.41421356f;
    int nx = n->nx, ny = n->ny;
    for (int y = 0; y < ny; y++)
        for (int x = 0; x < nx; x++) {
            int c = cidx(n, x, y);
            bool border = x == 0 || y == 0 || x == nx - 1 || y == ny - 1;
            n->clear[c] = !n->walk[c] ? 0.0f : border ? d1 : INF_DIST;
        }
    for (int y = 0; y < ny; y++)
        for (int x = 0; x < nx; x++) {
            float* v = &n->clear[cidx(n, x, y)];
            if (x > 0) *v = fminf(*v, n->clear[cidx(n, x - 1, y)] + d1);
            if (y > 0) *v = fminf(*v, n->clear[cidx(n, x, y - 1)] + d1);
            if (x > 0 && y > 0) *v = fminf(*v, n->clear[cidx(n, x - 1, y - 1)] + d2);
            if (x < nx - 1 && y > 0) *v = fminf(*v, n->clear[cidx(n, x + 1, y - 1)] + d2);
        }
    for (int y = ny - 1; y >= 0; y--)
        for (int x = nx - 1; x >= 0; x--) {
            float* v = &n->clear[cidx(n, x, y)];
            if (x < nx - 1) *v = fminf(*v, n->clear[cidx(n, x + 1, y)] + d1);
            if (y < ny - 1) *v = fminf(*v, n->clear[cidx(n, x, y + 1)] + d1);
            if (x < nx - 1 && y < ny - 1) *v = fminf(*v, n->clear[cidx(n, x + 1, y + 1)] + d2);
            if (x > 0 && y < ny - 1) *v = fminf(*v, n->clear[cidx(n, x - 1, y + 1)] + d2);
        }
}

// --- Flow fields --------------------------------------------------------------------------------------------------------

typedef struct HeapItem {
    float d;
    int c;
} HeapItem;

typedef struct Heap {
    HeapItem* a;
    int n, cap;
} Heap;

static bool heap_push(Heap* h, float d, int c) {
    if (h->n == h->cap) {
        int cap = h->cap ? h->cap * 2 : 4096;
        HeapItem* a = realloc(h->a, sizeof *a * (size_t)cap);
        if (!a) return false;
        h->a = a;
        h->cap = cap;
    }
    int i = h->n++;
    while (i > 0) {
        int p = (i - 1) / 2;
        if (h->a[p].d <= d) break;
        h->a[i] = h->a[p];
        i = p;
    }
    h->a[i] = (HeapItem){ d, c };
    return true;
}

static HeapItem heap_pop(Heap* h) {
    HeapItem top = h->a[0], last = h->a[--h->n];
    int i = 0;
    for (;;) {
        int l = 2 * i + 1, r = l + 1, m = i;
        float dm = last.d;
        if (l < h->n && h->a[l].d < dm) m = l, dm = h->a[l].d;
        if (r < h->n && h->a[r].d < dm) m = r;
        if (m == i) break;
        h->a[i] = h->a[m];
        i = m;
    }
    if (h->n > 0) h->a[i] = last;
    return top;
}

// A straight walk from cell a to the goal's point stays on walkable, roomy cells with steps no higher than a step.
static bool in_sight(const CrowdNav* n, int ax, int ay, vec3 goal) {
    float gx = (goal.x - n->x0) / n->cell - 0.5f, gy = (goal.y - n->y0) / n->cell - 0.5f;
    float dx = gx - (float)ax, dy = gy - (float)ay;
    int steps = (int)ceilf(fmaxf(fabsf(dx), fabsf(dy)) * 2.0f);
    if (steps > 160) return false; // far: the gradient (a long sight line is rarely clear and costs)
    int px = ax, py = ay;
    for (int k = 1; k <= steps; k++) {
        float u = (float)k / (float)steps;
        int x = (int)lroundf((float)ax + dx * u), y = (int)lroundf((float)ay + dy * u);
        if (x < 0 || y < 0 || x >= n->nx || y >= n->ny) return false;
        if (x == px && y == py) continue;
        int c = cidx(n, x, y);
        if (n->walk[c] != 1 || n->cost[c] > 1.5f) return false; // a wall, too tight, near a wall or a costly region
        if (fabsf(n->h[c] - n->h[cidx(n, px, py)]) > n->step) return false;
        px = x, py = y;
    }
    return true;
}

static void field_dirs(CrowdNav* n, Field* f, int g) {
    for (int y = 0; y < n->ny; y++)
        for (int x = 0; x < n->nx; x++) {
            int c = cidx(n, x, y);
            f->dir[c][0] = f->dir[c][1] = 0;
            if (!n->walk[c] || f->dist[c] >= INF_DIST || (n->goal_bits[c] >> g & 1)) continue;
            float vx = 0.0f, vy = 0.0f;
            float cx = n->x0 + ((float)x + 0.5f) * n->cell, cy = n->y0 + ((float)y + 0.5f) * n->cell;
            if (!f->region && n->walk[c] == 1 && in_sight(n, x, y, f->pos)) {
                vx = f->pos.x - cx, vy = f->pos.y - cy;
            } else {
                // the steepest neighbor, then the gradient when the four around are reachable (smoother)
                float best = f->dist[c];
                int bk = -1;
                for (int k = 0; k < 8; k++) {
                    if (!(n->link[c] >> k & 1)) continue;
                    int q = cidx(n, x + DX[k], y + DY[k]);
                    if (f->dist[q] < best) best = f->dist[q], bk = k;
                }
                if (bk >= 0) vx = (float)DX[bk], vy = (float)DY[bk];
                if ((n->link[c] & 0x55) == 0x55) { // the 4 straight neighbors joined
                    float gx = f->dist[cidx(n, x + 1, y)] - f->dist[cidx(n, x - 1, y)];
                    float gy = f->dist[cidx(n, x, y + 1)] - f->dist[cidx(n, x, y - 1)];
                    float gl = sqrtf(gx * gx + gy * gy);
                    if (gl > 1e-6f && fabsf(gx) < INF_DIST * 0.5f && fabsf(gy) < INF_DIST * 0.5f && -gx * vx - gy * vy > 0.0f) vx = -gx / gl, vy = -gy / gl;
                }
            }
            float l = sqrtf(vx * vx + vy * vy);
            if (l < 1e-9f) continue;
            f->dir[c][0] = (int8_t)lroundf(vx / l * 127.0f);
            f->dir[c][1] = (int8_t)lroundf(vy / l * 127.0f);
        }
}

static bool field_build(CrowdNav* n, int g) {
    Field* f = &n->f[g];
    int cells = n->nx * n->ny;
    for (int c = 0; c < cells; c++) f->dist[c] = INF_DIST;
    Heap h = { 0 };
    for (int c = 0; c < cells; c++)
        if ((n->goal_bits[c] >> g & 1) && n->walk[c]) {
            f->dist[c] = 0.0f;
            if (!heap_push(&h, 0.0f, c)) break;
        }
    float d1 = n->cell, d2 = n->cell * 1.41421356f;
    while (h.n > 0) {
        HeapItem it = heap_pop(&h);
        if (it.d > f->dist[it.c]) continue;
        int x = it.c % n->nx, y = it.c / n->nx;
        for (int k = 0; k < 8; k++) {
            if (!(n->link[it.c] >> k & 1)) continue;
            int q = cidx(n, x + DX[k], y + DY[k]);
            float len = (k & 1) ? d2 : d1;
            float dh = fabsf(n->h[q] - n->h[it.c]);
            float w = len * 0.5f * (n->cost[q] + n->cost[it.c]) * (1.0f + 1.5f * dh / len);
            float nd = it.d + w;
            if (nd < f->dist[q]) {
                f->dist[q] = nd;
                if (!heap_push(&h, nd, q)) break;
            }
        }
    }
    free(h.a);
    field_dirs(n, f, g);
    return true;
}

// The cells of goal g: within its radius of its point, its object's footprint (radius 0), else the nearest walkable.
static void goal_cells(CrowdNav* n, const Scene* s, const CrowdGoalDesc* gd, int g, vec3 pos) {
    Field* f = &n->f[g];
    int cells = n->nx * n->ny;
    uint8_t bit = (uint8_t)(1u << g);
    for (int c = 0; c < cells; c++) n->goal_bits[c] &= (uint8_t)~bit;
    f->pos = pos;
    f->radius = gd->radius;
    f->region = false;
    f->cx = (int)floorf((pos.x - n->x0) / n->cell);
    f->cy = (int)floorf((pos.y - n->y0) / n->cell);
    int count = 0;
    if (gd->radius <= 0.0f && gd->object >= 0 && s->objects[gd->object].type == OBJ_MESH) {
        uint8_t* mark = calloc((size_t)cells, 1);
        if (mark && footprint(n, s, gd->object, mark)) {
            for (int c = 0; c < cells; c++)
                if (mark[c] && n->walk[c]) n->goal_bits[c] |= bit, count++;
            f->region = count > 0;
        }
        free(mark);
    }
    if (!count) {
        float r = gd->radius > 0.0f ? gd->radius : 1.0f;
        int rc = (int)ceilf(r / n->cell) + 1;
        for (int y = f->cy - rc; y <= f->cy + rc; y++)
            for (int x = f->cx - rc; x <= f->cx + rc; x++) {
                if (x < 0 || y < 0 || x >= n->nx || y >= n->ny) continue;
                float px = n->x0 + ((float)x + 0.5f) * n->cell - pos.x, py = n->y0 + ((float)y + 0.5f) * n->cell - pos.y;
                int c = cidx(n, x, y);
                if (px * px + py * py <= r * r && n->walk[c]) n->goal_bits[c] |= bit, count++;
            }
    }
    if (!count) { // in a wall or off the ground: the nearest walkable cell
        int best = -1;
        float bd = 1e30f;
        for (int c = 0; c < cells; c++) {
            if (n->walk[c] != 1) continue;
            float px = n->x0 + ((float)(c % n->nx) + 0.5f) * n->cell - pos.x, py = n->y0 + ((float)(c / n->nx) + 0.5f) * n->cell - pos.y;
            if (px * px + py * py < bd) bd = px * px + py * py, best = c;
        }
        if (best >= 0) n->goal_bits[best] |= bit;
    }
}

CrowdNav* crowd_nav_build(const Scene* s, const CrowdNavInput* in) {
    double t0 = tl_time_seconds();
    const CrowdDesc* d = in->d;
    CrowdNav* n = calloc(1, sizeof *n);
    if (!n) return NULL;
    float pad = fmaxf(d->nav_pad, 0.0f);
    float lx = in->lo[0] - pad, ly = in->lo[1] - pad, hx = in->hi[0] + pad, hy = in->hi[1] + pad;
    if (hx - lx < 1.0f) hx = lx + 1.0f;
    if (hy - ly < 1.0f) hy = ly + 1.0f;
    n->cell = fmaxf(d->nav_cell, 0.05f);
    while ((double)ceilf((hx - lx) / n->cell) * ceilf((hy - ly) / n->cell) > MAX_CELLS) n->cell *= 1.25f;
    n->nx = (int)ceilf((hx - lx) / n->cell) + 1;
    n->ny = (int)ceilf((hy - ly) / n->cell) + 1;
    n->x0 = lx, n->y0 = ly;
    n->step = fmaxf(d->nav_step, 0.0f);
    n->radius = fmaxf(d->nav_radius, 0.0f);
    size_t cells = (size_t)n->nx * (size_t)n->ny;
    n->h = malloc(sizeof *n->h * cells);
    n->walk = malloc(cells);
    n->link = calloc(cells, 1);
    n->cost = malloc(sizeof *n->cost * cells);
    n->clear = malloc(sizeof *n->clear * cells);
    n->goal_bits = calloc(cells, 1);
    if (!n->h || !n->walk || !n->link || !n->cost || !n->clear || !n->goal_bits) {
        crowd_nav_free(n);
        return NULL;
    }
    // 1. the ground: its height under each cell, too steep is blocked
    HeightCtx hc = { n, in->ground, in->ground_z, 0.0f, cosf(fminf(fmaxf(d->nav_slope, 0.0f), 1.5707f)) };
    if (in->ground && in->ground->nnodes) hc.top = in->ground->hi[2] + 1.0f;
    if (n->ny > 1) tl_parallel_for(n->ny, height_row, &hc);
    else height_row(&hc, 0);
    // 2. the walls: a triangle rising in a cell's column between a step and a head above its ground
    if (in->walls && in->walls->ntri) {
        float band_lo = n->step, band_hi = fmaxf(d->nav_height, n->step + 0.1f);
        for (int t = 0; t < in->walls->ntri; t++) {
            const float* tr = in->walls->tri + (size_t)t * 9;
            float tlx = fminf(tr[0], fminf(tr[3], tr[6])), thx = fmaxf(tr[0], fmaxf(tr[3], tr[6]));
            float tly = fminf(tr[1], fminf(tr[4], tr[7])), thy = fmaxf(tr[1], fmaxf(tr[4], tr[7]));
            int ix0 = (int)floorf((tlx - n->x0) / n->cell), ix1 = (int)floorf((thx - n->x0) / n->cell);
            int iy0 = (int)floorf((tly - n->y0) / n->cell), iy1 = (int)floorf((thy - n->y0) / n->cell);
            if (ix1 < 0 || iy1 < 0 || ix0 >= n->nx || iy0 >= n->ny) continue;
            if (ix0 < 0) ix0 = 0;
            if (iy0 < 0) iy0 = 0;
            if (ix1 >= n->nx) ix1 = n->nx - 1;
            if (iy1 >= n->ny) iy1 = n->ny - 1;
            for (int y = iy0; y <= iy1; y++)
                for (int x = ix0; x <= ix1; x++) {
                    int c = cidx(n, x, y);
                    if (!n->walk[c]) continue;
                    float x0 = n->x0 + (float)x * n->cell, y0 = n->y0 + (float)y * n->cell, zlo, zhi;
                    if (!clip_column(tr, x0, x0 + n->cell, y0, y0 + n->cell, &zlo, &zhi)) continue;
                    if (zhi > n->h[c] + band_lo && zlo < n->h[c] + band_hi) n->walk[c] = 0;
                }
        }
    }
    // 3. the repellers and the forbidden regions
    for (int r = 0; r < in->nrep; r++) {
        const float* rp = in->rep[r];
        for (size_t c = 0; c < cells; c++) {
            if (!n->walk[c]) continue;
            float px = n->x0 + ((float)(c % (size_t)n->nx) + 0.5f) * n->cell - rp[0];
            float py = n->y0 + ((float)(c / (size_t)n->nx) + 0.5f) * n->cell - rp[1];
            bool inside = rp[2] > 0.0f ? px * px + py * py < rp[2] * rp[2]
                                       : fabsf(px * rp[3] + py * rp[4]) < rp[5] && fabsf(-px * rp[4] + py * rp[3]) < rp[6];
            if (inside) n->walk[c] = 0;
        }
    }
    for (size_t c = 0; c < cells; c++) n->cost[c] = 1.0f;
    uint8_t* mark = d->region_count ? malloc(cells) : NULL;
    for (int r = 0; mark && r < d->region_count; r++) {
        memset(mark, 0, cells);
        footprint(n, s, d->regions[r].object, mark);
        for (size_t c = 0; c < cells; c++) {
            if (!mark[c]) continue;
            if (d->regions[r].mode == CROWD_REGION_BLOCK) n->walk[c] = 0;
            else n->cost[c] *= fmaxf(d->regions[r].cost, 0.05f);
        }
    }
    free(mark);
    // 4. the clearance; near the walls costs more, where an agent doesn't fit costs a lot (never quite closed: an
    // agent pushed into it still finds its way out)
    clearance(n);
    float wc = fmaxf(d->nav_wall_cost, 0.0f), wd = fmaxf(d->nav_wall_dist, 0.01f);
    for (size_t c = 0; c < cells; c++) {
        if (!n->walk[c]) {
            n->blocked++;
            continue;
        }
        n->walkable++;
        float room = n->clear[c] - 0.5f * n->cell; // to the wall's face, not its cell's center
        if (room < n->radius) {
            n->walk[c] = 2;
            n->cost[c] *= 25.0f;
        } else if (wc > 0.0f) {
            n->cost[c] *= 1.0f + wc * fmaxf(0.0f, 1.0f - (room - n->radius) / wd);
        }
    }
    // 5. the steps between neighbors (no corner cutting past a blocked cell)
    for (int y = 0; y < n->ny; y++)
        for (int x = 0; x < n->nx; x++) {
            int c = cidx(n, x, y);
            if (!n->walk[c]) continue;
            uint8_t m = 0;
            for (int k = 0; k < 8; k++) {
                int qx = x + DX[k], qy = y + DY[k];
                if (qx < 0 || qy < 0 || qx >= n->nx || qy >= n->ny) continue;
                int q = cidx(n, qx, qy);
                if (!n->walk[q] || fabsf(n->h[q] - n->h[c]) > n->step) continue;
                if ((k & 1) && (!n->walk[cidx(n, qx, y)] || !n->walk[cidx(n, x, qy)])) continue;
                m |= (uint8_t)(1u << k);
            }
            n->link[c] = m;
        }
    // 6. the goals and their fields
    n->ngoals = d->goal_count;
    for (int g = 0; g < n->ngoals; g++) {
        n->f[g].dist = malloc(sizeof(float) * cells);
        n->f[g].dir = malloc(sizeof *n->f[g].dir * cells);
        if (!n->f[g].dist || !n->f[g].dir) {
            n->ngoals = g + 1;
            crowd_nav_free(n);
            return NULL;
        }
        goal_cells(n, s, &d->goals[g], g, in->goal_pos[g]);
        field_build(n, g);
    }
    n->build_ms = (tl_time_seconds() - t0) * 1e3;
    return n;
}

bool crowd_nav_set_extra_cost(CrowdNav* n, float (*extra)(void* user, float x, float y), void* user) {
    if (!n) return false;
    int cells = n->nx * n->ny;
    if (!n->cost0) {
        if (!extra) return false;
        n->cost0 = malloc(sizeof *n->cost0 * (size_t)cells);
        if (!n->cost0) return false;
        memcpy(n->cost0, n->cost, sizeof *n->cost0 * (size_t)cells);
    }
    bool changed = false;
    for (int y = 0; y < n->ny; y++)
        for (int x = 0; x < n->nx; x++) {
            int c = cidx(n, x, y);
            float e = extra ? extra(user, n->x0 + ((float)x + 0.5f) * n->cell, n->y0 + ((float)y + 0.5f) * n->cell) : 0.0f;
            float v = n->cost0[c] * (1.0f + (e > 0.0f ? e : 0.0f));
            if (fabsf(v - n->cost[c]) > 0.02f * n->cost[c]) changed = true;
            n->cost[c] = v;
        }
    if (changed)
        for (int g = 0; g < n->ngoals; g++) field_build(n, g);
    return changed;
}

float crowd_nav_cost_at(const CrowdNav* n, vec3 p) {
    if (!n) return 0.0f;
    int x = (int)floorf((p.x - n->x0) / n->cell), y = (int)floorf((p.y - n->y0) / n->cell);
    return x >= 0 && y >= 0 && x < n->nx && y < n->ny ? n->cost[cidx(n, x, y)] : 0.0f;
}

bool crowd_nav_update_goal(CrowdNav* n, const Scene* s, int g, vec3 pos) {
    if (!n || g < 0 || g >= n->ngoals) return false;
    Field* f = &n->f[g];
    int cx = (int)floorf((pos.x - n->x0) / n->cell), cy = (int)floorf((pos.y - n->y0) / n->cell);
    if (cx == f->cx && cy == f->cy) {
        f->pos = pos;
        return false;
    }
    CrowdGoalDesc gd = { -1, 1.0f, f->radius > 0.0f ? f->radius : 1.0f, CROWD_ARRIVE_STOP };
    goal_cells(n, s, &gd, g, pos);
    field_build(n, g);
    return true;
}

// --- Queries ----------------------------------------------------------------------------------------------------------

static bool cell_of(const CrowdNav* n, vec3 p, int* x, int* y) {
    *x = (int)floorf((p.x - n->x0) / n->cell);
    *y = (int)floorf((p.y - n->y0) / n->cell);
    return *x >= 0 && *y >= 0 && *x < n->nx && *y < n->ny;
}

vec3 crowd_nav_dir(const CrowdNav* n, int g, vec3 p) {
    if (!n || g < 0 || g >= n->ngoals) return v3(0, 0, 0);
    const Field* f = &n->f[g];
    // the four cells around p (their centers), weighed bilinearly
    float fx = (p.x - n->x0) / n->cell - 0.5f, fy = (p.y - n->y0) / n->cell - 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float u = fx - (float)x0, v = fy - (float)y0;
    float sx = 0.0f, sy = 0.0f, sw = 0.0f;
    for (int k = 0; k < 4; k++) {
        int x = x0 + (k & 1), y = y0 + (k >> 1);
        if (x < 0 || y < 0 || x >= n->nx || y >= n->ny) continue;
        int c = cidx(n, x, y);
        if (!n->walk[c] || f->dist[c] >= INF_DIST) continue;
        float w = ((k & 1) ? u : 1.0f - u) * ((k >> 1) ? v : 1.0f - v);
        sx += w * (float)f->dir[c][0];
        sy += w * (float)f->dir[c][1];
        sw += w;
    }
    int cx, cy;
    if (sw < 1e-6f && cell_of(n, p, &cx, &cy)) { // in a blocked cell: toward the nearest walkable neighbor's way
        vec3 gr;
        crowd_nav_clearance(n, p, &gr);
        return gr;
    }
    float l = sqrtf(sx * sx + sy * sy);
    return l > 1e-3f * 127.0f ? v3(sx / l, sy / l, 0) : v3(0, 0, 0);
}

float crowd_nav_dist(const CrowdNav* n, int g, vec3 p) {
    int x, y;
    if (!n || g < 0 || g >= n->ngoals || !cell_of(n, p, &x, &y)) return INF_DIST;
    float d = n->f[g].dist[cidx(n, x, y)];
    if (d < INF_DIST) return d;
    for (int k = 0; k < 8; k++) { // a blocked cell: its best neighbor
        int qx = x + DX[k], qy = y + DY[k];
        if (qx < 0 || qy < 0 || qx >= n->nx || qy >= n->ny) continue;
        d = fminf(d, n->f[g].dist[cidx(n, qx, qy)] + n->cell);
    }
    return d;
}

bool crowd_nav_inside_goal(const CrowdNav* n, int g, vec3 p) {
    int x, y;
    if (!n || g < 0 || g >= n->ngoals || !cell_of(n, p, &x, &y)) return false;
    return (n->goal_bits[cidx(n, x, y)] >> g & 1) != 0;
}

float crowd_nav_clearance(const CrowdNav* n, vec3 p, vec3* grad) {
    if (grad) *grad = v3(0, 0, 0);
    int x, y;
    if (!n || !cell_of(n, p, &x, &y)) return 0.0f;
    float c = n->clear[cidx(n, x, y)];
    if (grad) {
        float gx = 0.0f, gy = 0.0f;
        if (x > 0 && x < n->nx - 1) gx = n->clear[cidx(n, x + 1, y)] - n->clear[cidx(n, x - 1, y)];
        if (y > 0 && y < n->ny - 1) gy = n->clear[cidx(n, x, y + 1)] - n->clear[cidx(n, x, y - 1)];
        float l = sqrtf(gx * gx + gy * gy);
        if (l > 1e-6f) *grad = v3(gx / l, gy / l, 0);
    }
    return c;
}

bool crowd_nav_is_walkable(const CrowdNav* n, vec3 p) {
    int x, y;
    return n && cell_of(n, p, &x, &y) && n->walk[cidx(n, x, y)] != 0;
}

void crowd_nav_get_stats(const CrowdNav* n, CrowdNavStats* out) {
    memset(out, 0, sizeof *out);
    if (!n) return;
    out->built = true;
    out->nx = n->nx;
    out->ny = n->ny;
    out->cell = n->cell;
    out->walkable = n->walkable;
    out->blocked = n->blocked;
    out->goals = n->ngoals;
    out->build_ms = n->build_ms;
}

// --- Drawn in the viewport --------------------------------------------------------------------------------------------

static void push_vert(CrowdDebugVert* v, float x, float y, float z, const float c[4]) {
    v->pos[0] = x, v->pos[1] = y, v->pos[2] = z;
    memcpy(v->col, c, sizeof v->col);
}

void crowd_nav_draw(const CrowdNav* n, bool flow, CrowdDebugVert** tris, int* ntris, CrowdDebugVert** lines, int* nlines) {
    *tris = *lines = NULL;
    *ntris = *nlines = 0;
    if (!n) return;
    int cells = n->nx * n->ny;
    int st = 1;
    while ((cells / (st * st)) > 24000) st++;
    int qx = (n->nx + st - 1) / st, qy = (n->ny + st - 1) / st;
    CrowdDebugVert* t = malloc(sizeof *t * 6 * (size_t)qx * (size_t)qy);
    if (!t) return;
    int nt = 0;
    static const float WALK[4] = { 0.25f, 0.85f, 0.35f, 0.28f }, TIGHT[4] = { 0.95f, 0.6f, 0.15f, 0.35f };
    static const float WALL[4] = { 0.9f, 0.15f, 0.12f, 0.45f }, GOAL[4] = { 0.25f, 0.5f, 1.0f, 0.5f };
    for (int y = 0; y < n->ny; y += st)
        for (int x = 0; x < n->nx; x += st) {
            int c = cidx(n, x, y);
            float col[4];
            if (n->goal_bits[c]) memcpy(col, GOAL, sizeof col);
            else if (n->walk[c] == 1) {
                // costlier cells warmer (regions, near the walls)
                float k = fminf((n->cost[c] - 1.0f) / 3.0f, 1.0f);
                for (int j = 0; j < 4; j++) col[j] = WALK[j] + (TIGHT[j] - WALK[j]) * k;
            } else if (n->walk[c] == 2) memcpy(col, TIGHT, sizeof col);
            else {
                bool edge = false; // only the blocked cells next to walkable ones (the walls' outline)
                for (int k = 0; k < 8 && !edge; k++) {
                    int ax = x + DX[k] * st, ay = y + DY[k] * st;
                    edge = ax >= 0 && ay >= 0 && ax < n->nx && ay < n->ny && n->walk[cidx(n, ax, ay)];
                }
                if (!edge) continue;
                memcpy(col, WALL, sizeof col);
            }
            float x0 = n->x0 + (float)x * n->cell, y0 = n->y0 + (float)y * n->cell, s = n->cell * (float)st * 0.92f;
            float z = n->h[c] + 0.04f;
            push_vert(&t[nt++], x0, y0, z, col), push_vert(&t[nt++], x0 + s, y0, z, col), push_vert(&t[nt++], x0 + s, y0 + s, z, col);
            push_vert(&t[nt++], x0, y0, z, col), push_vert(&t[nt++], x0 + s, y0 + s, z, col), push_vert(&t[nt++], x0, y0 + s, z, col);
        }
    *tris = t;
    *ntris = nt;
    if (!flow || !n->ngoals) return;
    int sa = st;
    while ((cells / (sa * sa)) * n->ngoals > 3000) sa++;
    int na = ((n->nx + sa - 1) / sa) * ((n->ny + sa - 1) / sa) * n->ngoals;
    CrowdDebugVert* l = malloc(sizeof *l * 6 * (size_t)na);
    if (!l) return;
    int nl = 0;
    static const float ARROW[8][4] = { { 1, 1, 1, 0.9f }, { 1, 0.85f, 0.2f, 0.9f }, { 0.4f, 0.9f, 1, 0.9f }, { 1, 0.4f, 0.9f, 0.9f },
                                       { 0.6f, 1, 0.4f, 0.9f }, { 1, 0.5f, 0.3f, 0.9f }, { 0.7f, 0.7f, 1, 0.9f }, { 1, 1, 0.5f, 0.9f } };
    for (int g = 0; g < n->ngoals; g++)
        for (int y = sa / 2; y < n->ny; y += sa)
            for (int x = sa / 2; x < n->nx; x += sa) {
                int c = cidx(n, x, y);
                const Field* f = &n->f[g];
                if (!n->walk[c] || (!f->dir[c][0] && !f->dir[c][1]) || nl + 6 > 6 * na) continue;
                float dx = (float)f->dir[c][0] / 127.0f, dy = (float)f->dir[c][1] / 127.0f;
                float len = n->cell * (float)sa * 0.7f;
                float cx = n->x0 + ((float)x + 0.5f) * n->cell, cy = n->y0 + ((float)y + 0.5f) * n->cell, z = n->h[c] + 0.08f;
                float ex = cx + dx * len, ey = cy + dy * len;
                const float* col = ARROW[g & 7];
                push_vert(&l[nl++], cx - dx * len * 0.3f, cy - dy * len * 0.3f, z, col), push_vert(&l[nl++], ex, ey, z, col);
                float hx = -dx * len * 0.35f, hy = -dy * len * 0.35f; // the head
                push_vert(&l[nl++], ex, ey, z, col), push_vert(&l[nl++], ex + hx * 0.8f - hy * 0.5f, ey + hy * 0.8f + hx * 0.5f, z, col);
                push_vert(&l[nl++], ex, ey, z, col), push_vert(&l[nl++], ex + hx * 0.8f + hy * 0.5f, ey + hy * 0.8f - hx * 0.5f, z, col);
            }
    *lines = l;
    *nlines = nl;
}
