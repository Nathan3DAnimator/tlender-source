// Real-time engine: virtual textures (rt_gpu.h), the idea of Unreal's Runtime Virtual Texturing / sparse textures for
// this engine's images. A large image is cut into tiles of 128 x 128 texels that stay in RAM (the converted texels); the
// GPU keeps a pool of physical pages, a page table per image and a small image of each one (the tail, always there).
// The shader (rt_shade.comp, ktex_fetch) reads a texel through the page table; a tile that isn't in the pool reads the
// tail and sets its bit in the feedback buffer. When a frame is done its feedback comes back to the CPU, and the next
// frames upload the tiles it missed into free pages (or the ones used longest ago): only what the camera sees is on the
// GPU, however large and many the images are.
#include "rt_gpu.h"

#include <stdlib.h>
#include <string.h>

#include "kernel/kernel_types.h"

#define VT_TILE 128
#define VT_TILE_TEXELS (VT_TILE * VT_TILE)
#define VT_MIN_TEXELS (1024 * 1024)  // images from 1 MP (4 MB) on are virtual
#define VT_TAIL_MAX 128              // the tail's longer side
#define VT_BASE 0x40000000           // texel indices from here on are virtual (rt_shade.comp)
#define VT_IMG_WORDS 8               // per image in the info buffer
#define VT_HEADER 8
#define VT_UPLOADS_VIEW 48           // tiles uploaded per frame (viewport)
#define VT_UPLOADS_FINAL 512         // (final render)

typedef struct VtImage {
    uint32_t src;        // first texel in the converted texels (RAM)
    int w, h, tx, ty;    // size, tiles
    uint32_t vbase;      // virtual texel index
    uint32_t pt;         // its page table in the info buffer (after the header and the images)
    uint32_t tail, tw, th;
} VtImage;

typedef struct RtVt {
    VtImage* img;
    int nimg;
    uint32_t ntiles;     // every image's tiles
    uint32_t* info_cpu;  // header, images, page tables
    uint32_t info_words;
    uint32_t pages;      // physical pages in the pool
    uint32_t* page_tile; // the tile each page holds (global tile index), UINT32_MAX: free
    uint32_t* tile_page; // the page of each tile, UINT32_MAX: not resident
    uint32_t* page_used; // last frame a page was read (from the feedback)
    uint32_t fb_words;   // feedback words per slot: bits of the tiles, then the pages' last use
    RtBuf info, phys, fb, fbread[2];
    bool fb_pending[2];  // a frame's feedback was copied to fbread[slot]
    uint32_t* want;      // tiles to bring, from the last feedback
    uint32_t nwant, want_cap;
    uint32_t missing;    // tiles the last finished frame missed
    uint32_t uploads;    // tiles uploaded since the scene was set
    uint32_t* tex;       // the resident texels: plain images and the tails
    size_t ntex;
    const uint32_t* src; // the converted texels (v->c.rs.tex)
    int upload_budget;
    uint64_t full_bytes; // what the virtual images would take on the GPU
} RtVt;

static int kint(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}
static void kset(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }

void rt_vt_free(RtView* v) {
    RtVt* t = v->vt;
    if (!t) return;
    RtBuf* b[] = { &t->info, &t->phys, &t->fb, &t->fbread[0], &t->fbread[1] };
    for (int i = 0; i < 5; i++) rt_buf_destroy(v->d, b[i]);
    free(t->img);
    free(t->info_cpu);
    free(t->page_tile);
    free(t->tile_page);
    free(t->page_used);
    free(t->want);
    free(t->tex);
    free(t);
    v->vt = NULL;
}

static RtBuf g_placeholder_unused;

void rt_vt_buffers(RtView* v, RtBuf** info, RtBuf** phys, RtBuf** fb) {
    if (v->vt) {
        *info = &v->vt->info;
        *phys = &v->vt->phys;
        *fb = &v->vt->fb;
        return;
    }
    // no virtual image: the texels buffer stands in (never read past its header)
    (void)g_placeholder_unused;
    *info = *phys = *fb = &v->tex;
}

// Every texel record of the scene (images and UDIM tiles): their kfloats offsets.
static int texel_records(const RtCpuScene* c, int* out, int cap) {
    int n = 0, nimg = kint(c->kf, KD_OFFSET + KD_NUM_IMAGES), off = kint(c->kf, KD_OFFSET + KD_IMAGE_OFFSET);
    for (int i = 0; i < nimg; i++) {
        int rec = off + i * KIMG_SIZE, tiles = kint(c->kf, rec + KIMG_TILES);
        if (tiles <= 0) {
            if (n < cap) out[n] = rec;
            n++;
            continue;
        }
        int first = kint(c->kf, rec + KIMG_OFFSET);
        for (int k = 0; k < tiles; k++) {
            if (n < cap) out[n] = first + k * KIMG_SIZE;
            n++;
        }
    }
    return n;
}

bool rt_vt_setup(RtView* v) {
    RtCpuScene* c = &v->c;
    rt_vt_free(v);
    const RtSettings* set = NULL;
    (void)set;
    if (!c->rs.tex || !c->rs.ntex || !c->vt_on) return true;
    int nrec = texel_records(c, NULL, 0);
    int* recs = malloc(sizeof(int) * (size_t)(nrec ? nrec : 1));
    if (!recs) return true;
    texel_records(c, recs, nrec);
    // which records are virtual (a texel range read by several records is converted once)
    RtVt* t = calloc(1, sizeof *t);
    if (!t) {
        free(recs);
        return true;
    }
    t->img = calloc((size_t)(nrec ? nrec : 1), sizeof *t->img);
    bool* virt = calloc((size_t)(nrec ? nrec : 1), sizeof(bool));
    if (!t->img || !virt) {
        free(recs), free(virt), free(t->img), free(t);
        return true;
    }
    uint32_t vbase = 0;
    for (int r = 0; r < nrec; r++) {
        int w = kint(c->kf, recs[r] + KIMG_WIDTH), h = kint(c->kf, recs[r] + KIMG_HEIGHT);
        uint32_t src = (uint32_t)kint(c->kf, recs[r] + KIMG_OFFSET);
        if ((int64_t)w * h < VT_MIN_TEXELS || src + (size_t)w * h > c->rs.ntex) continue;
        if ((uint64_t)vbase + (uint64_t)w * h >= 0x3FFFFFFFull) break;
        int dup = -1;
        for (int q = 0; q < t->nimg && dup < 0; q++)
            if (t->img[q].src == src && t->img[q].w == w && t->img[q].h == h) dup = q;
        virt[r] = true;
        if (dup >= 0) continue;
        VtImage* im = &t->img[t->nimg++];
        im->src = src;
        im->w = w, im->h = h;
        im->tx = (w + VT_TILE - 1) / VT_TILE, im->ty = (h + VT_TILE - 1) / VT_TILE;
        im->vbase = vbase;
        vbase += (uint32_t)w * (uint32_t)h;
        im->pt = t->ntiles; // (relative; the info layout adds the header and the images)
        t->ntiles += (uint32_t)(im->tx * im->ty);
        int s = 1;
        while (w / s > VT_TAIL_MAX || h / s > VT_TAIL_MAX) s *= 2;
        im->tw = (uint32_t)((w + s - 1) / s), im->th = (uint32_t)((h + s - 1) / s);
        t->full_bytes += (uint64_t)w * h * 4;
    }
    if (t->nimg == 0) {
        free(recs), free(virt), free(t->img), free(t);
        return true;
    }
    // the resident texels: every plain record's texels (copied once per range) and the tails
    size_t keep = 0;
    for (int r = 0; r < nrec; r++)
        if (!virt[r]) keep += (size_t)kint(c->kf, recs[r] + KIMG_WIDTH) * kint(c->kf, recs[r] + KIMG_HEIGHT);
    for (int q = 0; q < t->nimg; q++) keep += (size_t)t->img[q].tw * t->img[q].th;
    t->tex = malloc(sizeof(uint32_t) * (keep ? keep : 1));
    if (!t->tex) {
        free(recs), free(virt), free(t->img), free(t);
        return true;
    }
    size_t at = 0;
    for (int r = 0; r < nrec; r++) {
        int w = kint(c->kf, recs[r] + KIMG_WIDTH), h = kint(c->kf, recs[r] + KIMG_HEIGHT);
        uint32_t src = (uint32_t)kint(c->kf, recs[r] + KIMG_OFFSET);
        if (virt[r]) {
            for (int q = 0; q < t->nimg; q++)
                if (t->img[q].src == src && t->img[q].w == w && t->img[q].h == h) kset(c->kf, recs[r] + KIMG_OFFSET, (int)(VT_BASE + t->img[q].vbase));
            continue;
        }
        if (src + (size_t)w * h <= c->rs.ntex) memcpy(t->tex + at, c->rs.tex + src, sizeof(uint32_t) * (size_t)w * h);
        kset(c->kf, recs[r] + KIMG_OFFSET, (int)at);
        at += (size_t)w * h;
    }
    for (int q = 0; q < t->nimg; q++) { // the tails: a box filter of each image
        VtImage* im = &t->img[q];
        im->tail = (uint32_t)at;
        int sx = (im->w + (int)im->tw - 1) / (int)im->tw, sy = (im->h + (int)im->th - 1) / (int)im->th;
        for (uint32_t y = 0; y < im->th; y++)
            for (uint32_t x = 0; x < im->tw; x++) {
                uint32_t sum[4] = { 0, 0, 0, 0 }, n = 0;
                for (int dy = 0; dy < sy; dy++)
                    for (int dx = 0; dx < sx; dx++) {
                        int px = (int)x * sx + dx, py = (int)y * sy + dy;
                        if (px >= im->w || py >= im->h) continue;
                        uint32_t p = c->rs.tex[im->src + (size_t)py * im->w + px];
                        for (int k = 0; k < 4; k++) sum[k] += (p >> (k * 8)) & 255u;
                        n++;
                    }
                uint32_t p = 0;
                for (int k = 0; k < 4; k++) p |= ((n ? (sum[k] + n / 2) / n : 0u) & 255u) << (k * 8);
                t->tex[at + (size_t)y * im->tw + x] = p;
            }
        at += (size_t)im->tw * im->th;
    }
    t->ntex = at;
    free(recs);
    free(virt);
    // the info buffer: header, images, page tables (all tiles out)
    uint32_t pt0 = VT_HEADER + (uint32_t)t->nimg * VT_IMG_WORDS;
    t->info_words = pt0 + t->ntiles;
    t->info_cpu = malloc(sizeof(uint32_t) * t->info_words);
    t->pages = (uint32_t)((uint64_t)(c->vt_pool_mb > 4 ? c->vt_pool_mb : 4) * 1024 * 1024 / (VT_TILE_TEXELS * 4));
    if (t->pages > t->ntiles) t->pages = t->ntiles;
    if (t->pages < 1) t->pages = 1;
    t->page_tile = malloc(sizeof(uint32_t) * t->pages);
    t->page_used = calloc(t->pages, sizeof(uint32_t));
    t->tile_page = malloc(sizeof(uint32_t) * t->ntiles);
    t->fb_words = (t->ntiles + 31) / 32 + t->pages;
    if (!t->info_cpu || !t->page_tile || !t->page_used || !t->tile_page) {
        v->vt = t;
        rt_vt_free(v);
        return true;
    }
    uint32_t* hd = t->info_cpu;
    memset(hd, 0, sizeof(uint32_t) * VT_HEADER);
    hd[0] = (uint32_t)t->nimg;
    hd[1] = (t->ntiles + 31) / 32; // where the pages' last use starts in a feedback slot
    hd[2] = t->fb_words;
    for (int q = 0; q < t->nimg; q++) {
        VtImage* im = &t->img[q];
        uint32_t* e = hd + VT_HEADER + q * VT_IMG_WORDS;
        e[0] = im->vbase, e[1] = (uint32_t)im->w, e[2] = (uint32_t)im->h, e[3] = (uint32_t)im->tx;
        e[4] = pt0 + im->pt, e[5] = im->tail, e[6] = im->tw, e[7] = im->th;
        im->pt += pt0;
    }
    for (uint32_t k = pt0; k < t->info_words; k++) t->info_cpu[k] = 0xFFFFFFFFu;
    for (uint32_t p = 0; p < t->pages; p++) t->page_tile[p] = 0xFFFFFFFFu;
    for (uint32_t k = 0; k < t->ntiles; k++) t->tile_page[k] = 0xFFFFFFFFu;
    t->src = c->rs.tex;
    VkBufferUsageFlags sb = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bool ok = rt_buf_upload(v->d, &t->info, t->info_cpu, sizeof(uint32_t) * t->info_words, sb) &&
              rt_buf_upload(v->d, &t->phys, NULL, (VkDeviceSize)t->pages * VT_TILE_TEXELS * 4, sb) &&
              rt_buf_upload(v->d, &t->fb, NULL, sizeof(uint32_t) * 2 * t->fb_words, sb | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (int s = 0; ok && s < 2; s++)
        ok = rt_buf_create(v->d, &t->fbread[s], sizeof(uint32_t) * t->fb_words, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
             vkMapMemory(v->d->device, t->fbread[s].mem, 0, VK_WHOLE_SIZE, 0, &t->fbread[s].map) == VK_SUCCESS;
    if (ok) {
        VkCommandBuffer cmd = rt_begin_once(v->d);
        vkCmdFillBuffer(cmd, t->fb.buf, 0, VK_WHOLE_SIZE, 0);
        ok = rt_end_once(v->d, cmd);
    }
    v->vt = t;
    if (!ok) {
        rt_vt_free(v);
        return true; // the plain texels then (rt_scene_upload sees no virtual image... but the offsets changed)
    }
    t->upload_budget = VT_UPLOADS_VIEW;
    return true;
}

const uint32_t* rt_vt_texels(const RtView* v, size_t* n) {
    if (v->vt) {
        *n = v->vt->ntex;
        return v->vt->tex;
    }
    *n = v->c.rs.ntex;
    return v->c.rs.tex;
}

void rt_vt_ubo(const RtView* v, int32_t out[4]) {
    memset(out, 0, sizeof(int32_t) * 4);
    if (!v->vt) return;
    out[0] = v->vt->nimg;
    out[1] = (int32_t)v->vt->fb_words;
    out[2] = (int32_t)(v->frame & 1) * (int32_t)v->vt->fb_words; // this frame's feedback slot
    out[3] = (int32_t)(v->frame & 0x7FFFFFFF);
}

void rt_vt_set_budget(RtView* v, bool final) {
    if (v->vt) v->vt->upload_budget = final ? VT_UPLOADS_FINAL : VT_UPLOADS_VIEW;
}

uint32_t rt_vt_missing(const RtView* v) { return v->vt ? v->vt->missing + v->vt->nwant : 0; }

void rt_view_vt_stats(const RtView* v, RtVtStats* st) {
    memset(st, 0, sizeof *st);
    const RtVt* t = v->vt;
    if (!t) return;
    st->images = t->nimg;
    st->tiles = t->ntiles;
    st->pages = t->pages;
    for (uint32_t p = 0; p < t->pages; p++) st->resident += t->page_tile[p] != 0xFFFFFFFFu;
    st->missing = t->missing;
    st->uploads = t->uploads;
    st->pool_bytes = (uint64_t)t->pages * VT_TILE_TEXELS * 4;
    st->full_bytes = t->full_bytes;
    st->resident_texel_bytes = (uint64_t)t->ntex * 4;
}

// The feedback of the frame that used `slot` (its fence waited): the tiles it missed, the pages it read.
void rt_vt_frame_done(RtView* v, int slot) {
    RtVt* t = v->vt;
    if (!t || !t->fb_pending[slot]) return;
    t->fb_pending[slot] = false;
    const uint32_t* fb = t->fbread[slot].map;
    uint32_t bits = (t->ntiles + 31) / 32;
    for (uint32_t p = 0; p < t->pages; p++)
        if (fb[bits + p] > t->page_used[p]) t->page_used[p] = fb[bits + p];
    t->missing = 0;
    t->nwant = 0;
    for (uint32_t w = 0; w < bits; w++) {
        uint32_t m = fb[w];
        while (m) {
            uint32_t b = 0;
            while (!((m >> b) & 1u)) b++;
            m &= m - 1;
            uint32_t tile = w * 32 + b;
            if (tile >= t->ntiles || t->tile_page[tile] != 0xFFFFFFFFu) continue;
            t->missing++;
            if (t->nwant == t->want_cap) {
                uint32_t cap = t->want_cap ? t->want_cap * 2 : 256;
                uint32_t* g = realloc(t->want, sizeof(uint32_t) * cap);
                if (!g) break;
                t->want = g;
                t->want_cap = cap;
            }
            t->want[t->nwant++] = tile;
        }
    }
}

// The image and the tile coordinates of a global tile index.
static const VtImage* tile_image(const RtVt* t, uint32_t tile, int* tx, int* ty) {
    for (int q = 0; q < t->nimg; q++) {
        const VtImage* im = &t->img[q];
        uint32_t first = im->pt - (VT_HEADER + (uint32_t)t->nimg * VT_IMG_WORDS);
        uint32_t n = (uint32_t)(im->tx * im->ty);
        if (tile >= first && tile < first + n) {
            *tx = (int)((tile - first) % (uint32_t)im->tx);
            *ty = (int)((tile - first) / (uint32_t)im->tx);
            return im;
        }
    }
    return NULL;
}

VkDeviceSize rt_vt_upload_size(RtView* v) {
    RtVt* t = v->vt;
    if (!t) return 0;
    uint32_t n = t->nwant < (uint32_t)t->upload_budget ? t->nwant : (uint32_t)t->upload_budget;
    return (VkDeviceSize)n * (VT_TILE_TEXELS * 4 + 64) + 64;
}

// Uploads the tiles the last feedback asked for (into free pages, or the ones read longest ago), their page table
// entries, and clears this frame's feedback slot; after the frame, its feedback goes to the host (rt_vt_frame_done).
void rt_vt_record_uploads(VkCommandBuffer cmd, RtView* v, int slot) {
    RtVt* t = v->vt;
    if (!t) return;
    uint32_t now = (uint32_t)(v->frame & 0x7FFFFFFF);
    uint32_t n = t->nwant < (uint32_t)t->upload_budget ? t->nwant : (uint32_t)t->upload_budget;
    uint32_t cursor = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t tile = t->want[i];
        if (t->tile_page[tile] != 0xFFFFFFFFu) continue;
        // a free page, else the one read longest ago (not in the last two frames)
        uint32_t page = 0xFFFFFFFFu, oldest = 0xFFFFFFFFu;
        for (uint32_t k = 0; k < t->pages; k++) {
            uint32_t p = (cursor + k) % t->pages;
            if (t->page_tile[p] == 0xFFFFFFFFu) {
                page = p;
                break;
            }
            if (t->page_used[p] + 2 < now && t->page_used[p] < oldest) oldest = t->page_used[p], page = p;
        }
        if (page == 0xFFFFFFFFu) break; // every page is in use: the pool is full this frame
        cursor = page + 1;
        int tx, ty;
        const VtImage* im = tile_image(t, tile, &tx, &ty);
        if (!im) continue;
        uint32_t old = t->page_tile[page];
        if (old != 0xFFFFFFFFu) { // evicted: its page table entry out
            t->tile_page[old] = 0xFFFFFFFFu;
            int otx, oty;
            const VtImage* oim = tile_image(t, old, &otx, &oty);
            if (oim) {
                uint32_t e = oim->pt + (uint32_t)(oty * oim->tx + otx), none = 0xFFFFFFFFu;
                vkCmdUpdateBuffer(cmd, t->info.buf, sizeof(uint32_t) * e, 4, &none);
                t->info_cpu[e] = none;
            }
        }
        VkDeviceSize at;
        uint32_t* p = rt_ring_alloc(v, slot, VT_TILE_TEXELS * 4, &at);
        if (!p) break;
        for (int y = 0; y < VT_TILE; y++) {
            int sy = ty * VT_TILE + y;
            for (int x = 0; x < VT_TILE; x++) {
                int sx = tx * VT_TILE + x;
                p[y * VT_TILE + x] = sx < im->w && sy < im->h ? t->src[im->src + (size_t)sy * im->w + sx] : 0u;
            }
        }
        VkBufferCopy rg = { at, (VkDeviceSize)page * VT_TILE_TEXELS * 4, VT_TILE_TEXELS * 4 };
        vkCmdCopyBuffer(cmd, v->ring[slot].buf, t->phys.buf, 1, &rg);
        uint32_t e = im->pt + (uint32_t)(ty * im->tx + tx);
        vkCmdUpdateBuffer(cmd, t->info.buf, sizeof(uint32_t) * e, 4, &page);
        t->info_cpu[e] = page;
        t->page_tile[page] = tile;
        t->tile_page[tile] = page;
        t->page_used[page] = now;
        t->uploads++;
    }
    t->nwant = 0;
    // this frame's feedback slot, cleared
    vkCmdFillBuffer(cmd, t->fb.buf, sizeof(uint32_t) * (VkDeviceSize)slot * t->fb_words, sizeof(uint32_t) * t->fb_words, 0);
}

// After the shading: the frame's feedback to the host buffer of its slot.
void rt_vt_record_feedback(VkCommandBuffer cmd, RtView* v, int slot) {
    RtVt* t = v->vt;
    if (!t) return;
    VkBufferCopy rg = { sizeof(uint32_t) * (VkDeviceSize)slot * t->fb_words, 0, sizeof(uint32_t) * t->fb_words };
    vkCmdCopyBuffer(cmd, t->fb.buf, t->fbread[slot].buf, 1, &rg);
    t->fb_pending[slot] = true;
}
