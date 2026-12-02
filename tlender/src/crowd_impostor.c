// Crowds: impostors (crowd_internal.h) — far agents drawn as cards. Per agent type an atlas of the character seen from
// CROWD_IMP_YAWS angles around it (columns) at the rest pose and CROWD_IMP_FRAMES frames of every clip (rows),
// rasterized on the CPU from the pose cache (the coarser LOD's triangles, orthographic, a depth buffer per tile). A texel
// holds what the shader needs to light it like the meshes: the surface's normal (octahedral, agent space), which
// (part, slot) it is (its base color and the agent's tint for it, slot_*) and its coverage. The viewport turns each far
// agent's card to the eye around its up axis and picks the tile of the angle and of the pose's main clip frame.
#include "crowd_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

void crowd_impostor_free(CrowdImpostor* imp) {
    if (!imp) return;
    free(imp->px);
    free(imp);
}

static uint32_t oct8(vec3 n) {
    float l = fabsf(n.x) + fabsf(n.y) + fabsf(n.z);
    float x = l > 1e-12f ? n.x / l : 0.0f, y = l > 1e-12f ? n.y / l : 0.0f;
    if (n.z < 0.0f) {
        float ox = (1.0f - fabsf(y)) * (x >= 0.0f ? 1.0f : -1.0f), oy = (1.0f - fabsf(x)) * (y >= 0.0f ? 1.0f : -1.0f);
        x = ox, y = oy;
    }
    uint32_t a = (uint32_t)lroundf(clampf(x * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f);
    uint32_t b = (uint32_t)lroundf(clampf(y * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f);
    return a | b << 8;
}

typedef struct Tile {
    CrowdImpostor* imp;
    const CrowdTypeCache* c;
    int col, row;
    CrowdPose pose;
    uint8_t ids[CROWD_MAX_PARTS][CROWD_MAX_SLOTS];
} Tile;

static void raster_tile(Tile* t, float* depth, float* pos, float* nrm) {
    CrowdImpostor* imp = t->imp;
    const CrowdTypeCache* c = t->c;
    int tw = imp->tile_w, th = imp->tile_h;
    float ang = 2.0f * TL_PI * (float)t->col / (float)CROWD_IMP_YAWS;
    // the eye at angle `ang` around the agent, looking at it: right = (-sin, cos), toward the eye = (cos, sin)
    float ex = cosf(ang), ey = sinf(ang), rx = -ey, ry = ex;
    for (int i = 0; i < tw * th; i++) depth[i] = -1e30f;
    uint32_t* px = imp->px + (size_t)t->row * th * imp->w + (size_t)t->col * tw;
    for (int k = 0; k < c->part_count; k++) {
        const CrowdPart* p = &c->parts[k];
        crowd_part_pose(c, k, &t->pose, pos, nrm);
        bool lod = p->lod_indices[0] != NULL;
        for (int sl = 0; sl < p->slots; sl++) {
            uint32_t first = lod ? p->lod_slot_first[0][sl] : p->slot_first[sl];
            uint32_t count = lod ? p->lod_slot_count[0][sl] : p->slot_count[sl];
            const uint32_t* idx = lod ? p->lod_indices[0] : p->indices;
            uint32_t id = t->ids[k][sl];
            for (uint32_t i = first; i + 2 < first + count; i += 3) {
                float sx[3], sy[3], sz[3];
                vec3 nn[3];
                for (int v = 0; v < 3; v++) {
                    const float* q = pos + (size_t)idx[i + v] * 3;
                    sx[v] = ((q[0] * rx + q[1] * ry) / imp->half_w * 0.5f + 0.5f) * (float)tw;
                    sy[v] = (1.0f - (q[2] - imp->base) / imp->height) * (float)th;
                    sz[v] = q[0] * ex + q[1] * ey; // larger: nearer the eye
                    const float* m = nrm + (size_t)idx[i + v] * 3;
                    nn[v] = v3(m[0], m[1], m[2]);
                }
                float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
                if (fabsf(area) < 1e-9f) continue;
                int x0 = (int)floorf(fminf(sx[0], fminf(sx[1], sx[2]))), x1 = (int)ceilf(fmaxf(sx[0], fmaxf(sx[1], sx[2])));
                int y0 = (int)floorf(fminf(sy[0], fminf(sy[1], sy[2]))), y1 = (int)ceilf(fmaxf(sy[0], fmaxf(sy[1], sy[2])));
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 > tw - 1) x1 = tw - 1;
                if (y1 > th - 1) y1 = th - 1;
                for (int y = y0; y <= y1; y++)
                    for (int x = x0; x <= x1; x++) {
                        float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
                        float w0 = ((sx[1] - fx) * (sy[2] - fy) - (sx[2] - fx) * (sy[1] - fy)) / area;
                        float w1 = ((sx[2] - fx) * (sy[0] - fy) - (sx[0] - fx) * (sy[2] - fy)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                        float z = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
                        if (z <= depth[y * tw + x]) continue;
                        depth[y * tw + x] = z;
                        vec3 n = v3_add(v3_add(v3_scale(nn[0], w0), v3_scale(nn[1], w1)), v3_scale(nn[2], w2));
                        n = v3_dot(n, n) > 1e-12f ? v3_norm(n) : v3(ex, ey, 0);
                        if (n.x * ex + n.y * ey < 0.0f) n = v3_scale(n, -1.0f); // two-sided: the side seen
                        px[(size_t)y * imp->w + (size_t)x] = oct8(n) | id << 16 | 0xFFu << 24;
                    }
            }
        }
    }
}

typedef struct Job {
    CrowdImpostor* imp;
    const CrowdTypeCache* c;
    Tile* tiles;
    size_t corners;
} Job;

static void tile_task(void* arg, int index) {
    Job* j = arg;
    Tile* t = &j->tiles[index];
    float* depth = malloc(sizeof(float) * (size_t)j->imp->tile_w * (size_t)j->imp->tile_h);
    float* pos = malloc(sizeof(float) * 3 * j->corners);
    float* nrm = malloc(sizeof(float) * 3 * j->corners);
    if (depth && pos && nrm) raster_tile(t, depth, pos, nrm);
    free(depth), free(pos), free(nrm);
}

const CrowdImpostor* crowd_impostor(CrowdTypeCache* c) {
    if (c->imp) return c->imp;
    if (!c->valid || !c->part_count) return NULL;
    double t0 = tl_time_seconds();
    CrowdImpostor* imp = calloc(1, sizeof *imp);
    if (!imp) return NULL;
    float hw = 0.0f;
    hw = fmaxf(hw, fmaxf(fabsf(c->bmin.x), fabsf(c->bmax.x)));
    hw = fmaxf(hw, fmaxf(fabsf(c->bmin.y), fabsf(c->bmax.y)));
    imp->half_w = fmaxf(hw, 0.05f);
    imp->base = c->bmin.z;
    imp->height = fmaxf(c->bmax.z - c->bmin.z, 0.05f);
    imp->tile_h = 64;
    imp->tile_w = (int)lroundf(64.0f * 2.0f * imp->half_w / imp->height);
    if (imp->tile_w < 16) imp->tile_w = 16;
    if (imp->tile_w > 96) imp->tile_w = 96;
    imp->cols = CROWD_IMP_YAWS;
    imp->rows = 1 + c->clip_count * CROWD_IMP_FRAMES;
    imp->w = imp->cols * imp->tile_w;
    imp->h = imp->rows * imp->tile_h;
    imp->px = calloc((size_t)imp->w * (size_t)imp->h, sizeof *imp->px);
    int ntiles = imp->rows * imp->cols;
    Tile* tiles = calloc((size_t)ntiles, sizeof *tiles);
    if (!imp->px || !tiles) {
        free(tiles);
        crowd_impostor_free(imp);
        return NULL;
    }
    // the colors: one per (part, slot)
    uint8_t ids[CROWD_MAX_PARTS][CROWD_MAX_SLOTS];
    for (int k = 0; k < c->part_count; k++)
        for (int sl = 0; sl < c->parts[k].slots && imp->nslots < 255; sl++) {
            int id = imp->nslots++;
            memcpy(imp->slot_color[id], c->parts[k].slot_color[sl], sizeof imp->slot_color[id]);
            imp->slot_tint[id] = c->parts[k].slot_tint[sl];
            ids[k][sl] = (uint8_t)id;
        }
    imp->clip_row[0] = 0;
    for (int ci = 0; ci < c->clip_count; ci++) imp->clip_row[ci + 1] = 1 + ci * CROWD_IMP_FRAMES;
    size_t corners = 0;
    for (int k = 0; k < c->part_count; k++)
        if (c->parts[k].corners > corners) corners = c->parts[k].corners;
    for (int r = 0; r < imp->rows; r++)
        for (int col = 0; col < imp->cols; col++) {
            Tile* t = &tiles[r * imp->cols + col];
            t->imp = imp;
            t->c = c;
            t->col = col;
            t->row = r;
            memcpy(t->ids, ids, sizeof ids);
            if (r > 0) {
                int ci = (r - 1) / CROWD_IMP_FRAMES, f = (r - 1) % CROWD_IMP_FRAMES;
                const CrowdClip* cl = &c->clips[ci];
                t->pose.n = 1;
                t->pose.clip[0] = (int16_t)ci;
                t->pose.time[0] = cl->start + (cl->end - cl->start) * (float)f / (float)CROWD_IMP_FRAMES;
                t->pose.w[0] = 1.0f;
            }
        }
    Job j = { imp, c, tiles, corners };
    tl_parallel_for(ntiles, tile_task, &j);
    free(tiles);
    imp->build_ms = (tl_time_seconds() - t0) * 1e3;
    c->imp = imp;
    c->memory += sizeof(uint32_t) * (size_t)imp->w * (size_t)imp->h;
    return imp;
}
