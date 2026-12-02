#include "viewtex.h"

#include <math.h>
#include <string.h>

// 5 x 7 glyphs of the grid labels (rows top to bottom, bit 4 = leftmost column): A-H, then 1-8.
static const uint8_t GLYPHS[16][7] = {
    { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, // A
    { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E }, // B
    { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E }, // C
    { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E }, // D
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F }, // E
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }, // F
    { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E }, // G
    { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, // H
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, // 1
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F }, // 2
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E }, // 3
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, // 4
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E }, // 5
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E }, // 6
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, // 7
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, // 8
};

static uint32_t rgba8(float r, float g, float b) {
    uint32_t R = (uint32_t)(fminf(fmaxf(r, 0.0f), 1.0f) * 255.0f + 0.5f);
    uint32_t G = (uint32_t)(fminf(fmaxf(g, 0.0f), 1.0f) * 255.0f + 0.5f);
    uint32_t B = (uint32_t)(fminf(fmaxf(b, 0.0f), 1.0f) * 255.0f + 0.5f);
    return R | G << 8 | B << 16 | 0xFF000000u;
}

static void hsv_to_rgb(float h, float s, float v, float out[3]) {
    float hh = (h - floorf(h)) * 6.0f;
    int i = (int)hh;
    float f = hh - (float)i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    float rgb[6][3] = { { v, t, p }, { q, v, p }, { p, v, t }, { p, q, v }, { t, p, v }, { v, p, q } };
    memcpy(out, rgb[i % 6], sizeof(float) * 3);
}

// Fills a rectangle given with its top edge (texel rows grow upward: row 0 is the bottom).
static void fill_down(uint32_t* tx, int size, int x, int top, int w, int h, uint32_t c) {
    for (int y = top - h; y < top; y++)
        for (int i = x; i < x + w; i++)
            if (y >= 0 && y < size && i >= 0 && i < size) tx[(size_t)y * size + i] = c;
}

void viewtex_uv_grid(uint32_t* texels, int size) {
    int cell = size / VIEWTEX_GRID_CELLS, sub = cell / 4;
    int line = size / 512 > 1 ? size / 512 : 1;
    for (int y = 0; y < size; y++) {
        int row = y / cell;
        for (int x = 0; x < size; x++) {
            int col = x / cell;
            float rgb[3];
            hsv_to_rgb((float)col / VIEWTEX_GRID_CELLS, 0.62f, 0.95f - 0.035f * (float)row, rgb);
            float k = (((x % cell) / sub + (y % cell) / sub) & 1) ? 0.78f : 1.0f; // checker inside the cell
            if ((col + row) & 1) k *= 0.9f;                                       // cells alternate too
            bool border = x % cell < line || x % cell >= cell - line || y % cell < line || y % cell >= cell - line;
            if (border) k = 0.18f;
            texels[(size_t)y * size + x] = rgba8(rgb[0] * k, rgb[1] * k, rgb[2] * k);
        }
    }
    // Labels in the top-left corner of each cell: light box, dark letter + number.
    int px = cell / 32 > 1 ? cell / 32 : 1, margin = 2 * px;
    uint32_t box = rgba8(0.96f, 0.96f, 0.96f), ink = rgba8(0.05f, 0.05f, 0.05f);
    for (int row = 0; row < VIEWTEX_GRID_CELLS; row++)
        for (int col = 0; col < VIEWTEX_GRID_CELLS; col++) {
            int x0 = col * cell + line + margin, top = (row + 1) * cell - line - margin;
            fill_down(texels, size, x0, top, 15 * px, 11 * px, box);
            const uint8_t* g[2] = { GLYPHS[col], GLYPHS[8 + row] };
            for (int k = 0; k < 2; k++)
                for (int gy = 0; gy < 7; gy++)
                    for (int gx = 0; gx < 5; gx++)
                        if (g[k][gy] & (0x10 >> gx))
                            fill_down(texels, size, x0 + (2 + k * 6 + gx) * px, top - (2 + gy) * px, px, px, ink);
        }
}

const Node* viewtex_material_image_node(const Material* m) {
    if (!m || !m->tree) return NULL;
    const NodeTree* t = m->tree;
    if (t->active >= 0 && t->active < t->node_count && t->nodes[t->active].type == NODE_TEX_IMAGE &&
        t->nodes[t->active].image[0])
        return &t->nodes[t->active];
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_TEX_IMAGE && t->nodes[i].image[0]) return &t->nodes[i];
    return NULL;
}

const char* viewtex_material_image(const Material* m) {
    const Node* n = viewtex_material_image_node(m);
    return n ? n->image : NULL;
}

ViewTexSlot viewtex_slot(const Scene* s, const Object* o, int slot, int solid_color) {
    ViewTexSlot r;
    memset(&r, 0, sizeof r);
    r.color[0] = r.color[1] = r.color[2] = 1.0f;
    if (solid_color == SOLID_COLOR_UV_GRID) {
        r.grid = true;
        return r;
    }
    int mi = object_material(o, slot);
    if (mi < 0 || mi >= s->material_count) {
        memcpy(r.color, o->color, sizeof r.color);
        return r;
    }
    const Material* m = &s->materials[mi];
    const Node* node = solid_color == SOLID_COLOR_TEXTURE ? viewtex_material_image_node(m) : NULL;
    const char* path = node ? node->image : NULL;
    if (!path) {
        material_viewport_color(m, r.color);
        return r;
    }
    const TlImage* img = image_cache_get(path);
    bool tiles = false; // a UDIM image shows when one of its tiles can be read
    for (int k = 0; img && k < img->tile_count && !tiles; k++) tiles = img->tile[k] && img->tile[k]->texels;
    if (img && ((img->texels && img->width > 0 && img->height > 0) || tiles)) {
        r.image = img;
        bool has = img->has_alpha;
        for (int k = 0; k < img->tile_count && !has; k++) has = img->tile[k] && img->tile[k]->has_alpha;
        r.alpha = has && node->prop[3] != IMAGE_ALPHA_NONE;
    } else { // Blender's missing-image magenta
        r.color[0] = 1.0f;
        r.color[1] = 0.0f;
        r.color[2] = 1.0f;
    }
    return r;
}

int viewtex_tri_slot(const Mesh* m, uint32_t tri) {
    uint32_t f = tri < m->tri_count ? m->tri_face[tri] : 0;
    int slot = m->face_mat && f < m->face_count ? m->face_mat[f] : 0;
    return slot < TL_MAX_SLOTS ? slot : TL_MAX_SLOTS - 1;
}

void viewtex_group_triangles(const Mesh* m, uint32_t* out, uint32_t first[TL_MAX_SLOTS], uint32_t count[TL_MAX_SLOTS]) {
    memset(count, 0, sizeof(uint32_t) * TL_MAX_SLOTS);
    for (uint32_t t = 0; t < m->tri_count; t++) count[viewtex_tri_slot(m, t)] += 3;
    uint32_t at = 0, cursor[TL_MAX_SLOTS];
    for (int k = 0; k < TL_MAX_SLOTS; k++) {
        first[k] = count[k] ? at : 0;
        cursor[k] = at;
        at += count[k];
    }
    for (uint32_t t = 0; t < m->tri_count; t++) {
        int k = viewtex_tri_slot(m, t);
        for (int j = 0; j < 3; j++) out[cursor[k]++] = m->rindices[t * 3 + j];
    }
}

void viewtex_vertices(const Mesh* m, float* out) {
    for (uint32_t i = 0; i < m->rvert_count; i++) {
        float* o = out + (size_t)i * VIEWTEX_VERTEX_FLOATS;
        memcpy(o, m->rverts[i].pos, sizeof(float) * 3);
        memcpy(o + 3, m->rverts[i].nrm, sizeof(float) * 3);
        bool has = m->uv && i < m->loop_count;
        o[6] = has ? m->uv[i][0] : 0.0f;
        o[7] = has ? m->uv[i][1] : 0.0f;
    }
}
