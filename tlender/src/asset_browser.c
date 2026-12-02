// The Asset Browser (asset_browser.h): Unreal's Content Browser and Substance Painter's shelf over the libraries of
// app_assets.h. Results are searched only when the query or the index change; the grid draws the visible rows only and
// the thumbnails come from an atlas (8 pages of 64 cells of 128 px, least recently used out), decoded on a worker
// thread and requested on demand, so a library of 50 000 assets scrolls at the frame rate.
#include "asset_browser.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_assets.h"
#include "asset_internal.h"
#include "asset_types.h"
#include "image.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"
#include "viewtex.h"

// ---------------------------------------------------------------------------
// Thumbnail atlas
// ---------------------------------------------------------------------------

#define ATLAS_PAGES 8
#define ATLAS_SIDE 8                    // cells per page row
#define ATLAS_CELLS (ATLAS_PAGES * ATLAS_SIDE * ATLAS_SIDE)
#define ATLAS_PX (ATLAS_SIDE * ASSET_THUMB_SIZE)
#define DECODE_BATCH 48

typedef struct Cell {
    AssetId id;
    uint64_t used;
    int state; // 0 free, 1 decoding, 2 ready
} Cell;

typedef struct DecodeJob {
    int cell;
    uint8_t* png;
    size_t n;
    uint8_t* rgba;
} DecodeJob;

static TlImage s_pages[ATLAS_PAGES];
static bool s_page_dirty[ATLAS_PAGES];
static Cell s_cells[ATLAS_CELLS];
static uint64_t s_frame;
static DecodeJob s_queue[256]; // waiting for a batch
static int s_queue_n;
static DecodeJob s_batch[DECODE_BATCH];
static int s_batch_n;
static TlThread* s_dec_thread;
static volatile int32_t s_dec_done;

static int decode_worker(void* arg) {
    (void)arg;
    for (int i = 0; i < s_batch_n; i++) {
        DecodeJob* j = &s_batch[i];
        int w = 0, h = 0;
        uint8_t* px = png_decode_rgba(j->png, j->n, &w, &h, NULL, 0);
        if (px && (w != ASSET_THUMB_SIZE || h != ASSET_THUMB_SIZE)) { // an odd size: fitted
            uint8_t* fit = malloc(ASSET_THUMB_SIZE * ASSET_THUMB_SIZE * 4);
            if (fit) asset_thumb_fit(px, w, h, fit, ASSET_THUMB_SIZE);
            free(px);
            px = fit;
        }
        j->rgba = px;
    }
    tl_atomic_store(&s_dec_done, 1);
    return 0;
}

static void atlas_page_init(int p) {
    if (s_pages[p].texels) return;
    s_pages[p].texels = calloc((size_t)ATLAS_PX * ATLAS_PX, 4);
    s_pages[p].width = s_pages[p].height = ATLAS_PX;
    s_pages[p].has_alpha = true;
    snprintf(s_pages[p].path, sizeof s_pages[p].path, "tlender-asset-thumbs#%d", p);
}

static void cell_write(int c, const uint8_t* rgba) {
    int p = c / (ATLAS_SIDE * ATLAS_SIDE), k = c % (ATLAS_SIDE * ATLAS_SIDE);
    atlas_page_init(p);
    if (!s_pages[p].texels) return;
    int cx = (k % ATLAS_SIDE) * ASSET_THUMB_SIZE, cy = (k / ATLAS_SIDE) * ASSET_THUMB_SIZE;
    for (int y = 0; y < ASSET_THUMB_SIZE; y++)
        for (int x = 0; x < ASSET_THUMB_SIZE; x++) {
            const uint8_t* s = rgba + ((size_t)y * ASSET_THUMB_SIZE + x) * 4;
            uint32_t a = s[3]; // the cache keeps associated color (viewtex makes it straight again)
            uint32_t r = (s[0] * a + 127) / 255, g = (s[1] * a + 127) / 255, b = (s[2] * a + 127) / 255;
            s_pages[p].texels[(size_t)(cy + y) * ATLAS_PX + cx + x] = r | g << 8 | b << 16 | a << 24;
        }
    s_page_dirty[p] = true;
}

static void atlas_pump(void) {
    s_frame++;
    if (s_dec_thread && tl_atomic_load(&s_dec_done)) {
        tl_thread_join(s_dec_thread);
        s_dec_thread = NULL;
        for (int i = 0; i < s_batch_n; i++) {
            DecodeJob* j = &s_batch[i];
            Cell* c = &s_cells[j->cell];
            if (c->state == 1) {
                if (j->rgba) {
                    cell_write(j->cell, j->rgba);
                    c->state = 2;
                } else {
                    c->state = 0;
                    c->id = (AssetId){ 0, 0 };
                }
            }
            free(j->png);
            free(j->rgba);
        }
        s_batch_n = 0;
    }
    if (!s_dec_thread && s_queue_n) {
        s_batch_n = s_queue_n < DECODE_BATCH ? s_queue_n : DECODE_BATCH;
        memcpy(s_batch, s_queue + s_queue_n - s_batch_n, sizeof s_batch[0] * (size_t)s_batch_n); // the newest first
        s_queue_n -= s_batch_n;
        tl_atomic_store(&s_dec_done, 0);
        s_dec_thread = tl_thread_start(decode_worker, NULL);
        if (!s_dec_thread) decode_worker(NULL);
    }
    for (int p = 0; p < ATLAS_PAGES; p++)
        if (s_page_dirty[p]) { // one new texture per page and frame at most
            s_pages[p].revision++;
            s_page_dirty[p] = false;
        }
}

static int cell_find(AssetId id) {
    for (int i = 0; i < ATLAS_CELLS; i++)
        if (s_cells[i].state && asset_hash_eq(s_cells[i].id, id)) return i;
    return -1;
}

static int cell_alloc(AssetId id) {
    int best = -1;
    for (int i = 0; i < ATLAS_CELLS; i++) {
        if (!s_cells[i].state) {
            best = i;
            break;
        }
        if (s_cells[i].state == 2 && s_cells[i].used + 2 < s_frame && (best < 0 || s_cells[i].used < s_cells[best].used)) best = i;
    }
    if (best < 0) return -1;
    s_cells[best].id = id;
    s_cells[best].state = 1;
    s_cells[best].used = s_frame;
    return best;
}

static void cell_drop(AssetId id) {
    int c = cell_find(id);
    if (c >= 0 && s_cells[c].state == 2) {
        s_cells[c].state = 0;
        s_cells[c].id = (AssetId){ 0, 0 };
    }
}

// The atlas cell of an entry's thumbnail when it is ready (-1: not yet; it is loaded or made meanwhile).
static int thumb_cell(App* app, AssetDB* db, const AssetEntry* e) {
    int c = cell_find(e->id);
    if (c >= 0) {
        s_cells[c].used = s_frame;
        return s_cells[c].state == 2 ? c : -1;
    }
    int st = app_assets_thumb_state(app, e->id);
    if (st == 1 || st == -1) return -1;
    if (s_queue_n >= (int)(sizeof s_queue / sizeof s_queue[0])) return -1;
    c = cell_alloc(e->id); // first: with the atlas full of visible thumbnails nothing is read
    if (c < 0) return -1;
    size_t n = 0;
    uint8_t* png = asset_thumb_png(db, e, &n);
    if (!png) {
        s_cells[c].state = 0;
        s_cells[c].id = (AssetId){ 0, 0 };
        if (st == 0) app_assets_thumb_request(app, e->id);
        else app_assets_thumb_forget(app, e->id); // made but not readable: asked again later
        return -1;
    }
    s_queue[s_queue_n++] = (DecodeJob){ c, png, n, NULL };
    return -1;
}

static bool draw_cell(App* app, ImDrawList* dl, int c, ImVec2_c p0, ImVec2_c p1) {
    int p = c / (ATLAS_SIDE * ATLAS_SIDE), k = c % (ATLAS_SIDE * ATLAS_SIDE);
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &s_pages[p], NULL, NULL);
    if (!set) return false;
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    float u0 = (float)(k % ATLAS_SIDE) / ATLAS_SIDE, v0 = (float)(k / ATLAS_SIDE) / ATLAS_SIDE, d = 1.0f / ATLAS_SIDE;
    // viewtex puts row 0 of the texels at v = 0, and the cells were written top row first
    ImDrawList_AddImage(dl, ref, p0, p1, V2(u0, v0), V2(u0 + d, v0 + d), COL32(255, 255, 255, 255));
    return true;
}

// ---------------------------------------------------------------------------
// Views
// ---------------------------------------------------------------------------

typedef enum Source { SRC_FOLDER = 0, SRC_FAVORITES, SRC_COLLECTION } Source;

typedef struct Place {
    int lib; // -1: every library
    char folder[512];
    int source, collection;
} Place;

typedef struct View {
    char key[48];
    int style;
    Place at;
    Place hist[32];
    int hist_n, hist_pos;
    int category; // Shelf: index in the categories shown (-1 all, -2 favorites)
    char search[256];
    uint64_t type_mask;
    int sort;
    bool desc, list_view, recursive, hide_tree, show_folders;
    float thumb; // tile size (UI pixels at scale 1)
    float tree_w;
    int shelf_lib; // Shelf: library filter (-1 all)
    // results
    int* res;
    int res_n, res_cap;
    uint64_t res_key;
    char res_err[160];
    int* subfolders;
    int sub_n, sub_cap;
    // selection
    AssetId* sel;
    int sel_n, sel_cap;
    uint32_t* sel_tab; // index + 1, open addressing
    uint32_t sel_tab_cap;
    int anchor; // result index of the last click
    // misc
    bool focus_search, sync_tree;
    AssetId press_id;  // a click on a selected tile: it becomes the only one on release (unless it was dragged)
    float press_x, press_y;
    int ctx_entry, ctx_folder;
    bool open_asset_ctx, open_folder_ctx, show_details;
    AssetId ed_id; // the details panel's fields belong to this asset
    char ed_name[128], ed_tags[256], ed_author[128], ed_desc[1024];
    AssetId ctx_id, rename_id; // the entries of the context menu and of the rename field (indices change with the index)
    ImGuiID rename_key;
    int rename_entry, rename_folder;
    bool want_delete, want_new_folder, want_new_collection;
    char new_name[128];
    int last_hover_entry;
    double hover_since;
} View;

#define MAX_VIEWS 48
static View s_views[MAX_VIEWS];
static int s_view_n;

static View* view_get(const char* key, int style) {
    for (int i = 0; i < s_view_n; i++)
        if (!strcmp(s_views[i].key, key)) return &s_views[i];
    int i = s_view_n < MAX_VIEWS ? s_view_n++ : MAX_VIEWS - 1;
    View* v = &s_views[i];
    free(v->res);
    free(v->subfolders);
    free(v->sel);
    free(v->sel_tab);
    memset(v, 0, sizeof *v);
    snprintf(v->key, sizeof v->key, "%s", key);
    v->style = style;
    v->at.lib = 0; // the first library (the project's when a file is open)
    v->at.collection = -1;
    v->category = -1;
    v->shelf_lib = -1;
    v->thumb = style == ASSET_STYLE_SHELF ? 72.0f : 96.0f;
    v->tree_w = 220.0f;
    v->show_folders = true;
    v->anchor = -1;
    v->ctx_entry = v->ctx_folder = -1;
    v->rename_entry = v->rename_folder = -1;
    v->last_hover_entry = -1;
    v->res_key = ~0ull;
    return v;
}

// The selection: a list (in click order) with a hash table on top (index + 1 per slot), so "is it selected" stays O(1)
// for every drawn tile and selecting 50 000 assets is O(n).
static uint32_t sel_hash(AssetId id) { return (uint32_t)(id.lo ^ (id.hi >> 7)); }

static void sel_rebuild(View* v) {
    uint32_t cap = 64;
    while (cap < (uint32_t)v->sel_n * 2 + 16) cap *= 2;
    if (cap != v->sel_tab_cap) {
        uint32_t* t = realloc(v->sel_tab, sizeof *t * cap);
        if (!t) return;
        v->sel_tab = t;
        v->sel_tab_cap = cap;
    }
    memset(v->sel_tab, 0, sizeof *v->sel_tab * v->sel_tab_cap);
    for (int i = 0; i < v->sel_n; i++) {
        uint32_t h = sel_hash(v->sel[i]) & (v->sel_tab_cap - 1);
        while (v->sel_tab[h]) h = (h + 1) & (v->sel_tab_cap - 1);
        v->sel_tab[h] = (uint32_t)i + 1;
    }
}

static int sel_index(const View* v, AssetId id) {
    if (!v->sel_n || !v->sel_tab_cap) return -1;
    uint32_t m = v->sel_tab_cap - 1, h = sel_hash(id) & m;
    for (uint32_t k; (k = v->sel_tab[h]) != 0; h = (h + 1) & m)
        if (k - 1 < (uint32_t)v->sel_n && asset_hash_eq(v->sel[k - 1], id)) return (int)k - 1;
    return -1;
}

static bool sel_has(const View* v, AssetId id) { return sel_index(v, id) >= 0; }

static void sel_clear(View* v) {
    v->sel_n = 0;
    if (v->sel_tab) memset(v->sel_tab, 0, sizeof *v->sel_tab * v->sel_tab_cap);
}

static void sel_set(View* v, AssetId id, bool on) {
    int i = sel_index(v, id);
    if (!on) {
        if (i < 0) return;
        v->sel[i] = v->sel[--v->sel_n];
        sel_rebuild(v);
        return;
    }
    if (i >= 0) return;
    if (v->sel_n >= v->sel_cap) {
        int cap = v->sel_cap ? v->sel_cap * 2 : 32;
        AssetId* s = realloc(v->sel, sizeof *s * (size_t)cap);
        if (!s) return;
        v->sel = s;
        v->sel_cap = cap;
    }
    v->sel[v->sel_n++] = id;
    if ((uint32_t)v->sel_n * 2 + 16 > v->sel_tab_cap) sel_rebuild(v);
    else {
        uint32_t m = v->sel_tab_cap - 1, h = sel_hash(id) & m;
        while (v->sel_tab[h]) h = (h + 1) & m;
        v->sel_tab[h] = (uint32_t)v->sel_n;
    }
}

static void go(View* v, Place p) {
    if (!memcmp(&p, &v->at, sizeof p)) return;
    if (v->hist_pos < 32) {
        if (v->hist_pos == v->hist_n && v->hist_n == 32) { // full: the oldest goes
            memmove(v->hist, v->hist + 1, sizeof v->hist[0] * 31);
            v->hist_pos--;
            v->hist_n--;
        }
        v->hist[v->hist_pos] = v->at;
        v->hist_pos++;
        v->hist_n = v->hist_pos;
    }
    v->at = p;
    sel_clear(v);
    v->anchor = -1;
    v->sync_tree = true;
}

static void go_back(View* v) {
    if (v->hist_pos <= 0) return;
    if (v->hist_pos == v->hist_n && v->hist_n < 32) v->hist[v->hist_n++] = v->at;
    else if (v->hist_pos < v->hist_n) v->hist[v->hist_pos] = v->at;
    v->hist_pos--;
    v->at = v->hist[v->hist_pos];
    sel_clear(v);
}

static void go_forward(View* v) {
    if (v->hist_pos + 1 >= v->hist_n) return;
    v->hist[v->hist_pos] = v->at;
    v->hist_pos++;
    v->at = v->hist[v->hist_pos];
    sel_clear(v);
}

static void go_up(View* v) {
    Place p = v->at;
    if (p.source != SRC_FOLDER) {
        p.source = SRC_FOLDER;
    } else if (p.folder[0]) {
        char* s = strrchr(p.folder, '/');
        if (s) *s = '\0';
        else p.folder[0] = '\0';
    } else {
        p.lib = -1;
    }
    go(v, p);
}

static void go_folder(View* v, int lib, const char* folder) {
    Place p = { lib, "", SRC_FOLDER, -1 };
    snprintf(p.folder, sizeof p.folder, "%s", folder ? folder : "");
    go(v, p);
}

// The categories the Shelf shows: the caller's, else every category some registered type uses.
static int shelf_categories(const AssetBrowserOpts* o, int* out, int cap) {
    int n = 0;
    if (o && o->categories) {
        for (int i = 0; i < o->category_count && n < cap; i++) {
            int c = asset_category_find(o->categories[i]);
            if (c >= 0) out[n++] = c;
        }
        return n;
    }
    for (int c = 0; c < asset_category_count() && n < cap; c++) {
        bool used = false;
        for (int t = 0; t < asset_type_count() && !used; t++) {
            const AssetType* at = asset_type_get(t);
            used = at->category && !strcmp(at->category, asset_category_get(c)->id);
        }
        if (used) out[n++] = c;
    }
    return n;
}

static uint64_t hash_mix(uint64_t h, const void* d, size_t n) {
    const uint8_t* p = d;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static void refresh(App* app, AssetDB* db, View* v, const AssetBrowserOpts* o) {
    asset_db_index(db);
    if (v->at.lib >= db->lib_count) v->at.lib = db->lib_count ? 0 : -1; // the libraries were reloaded
    if (v->shelf_lib >= db->lib_count) v->shelf_lib = -1;
    int cats[ASSET_MAX_CATEGORIES];
    int nc = shelf_categories(o, cats, ASSET_MAX_CATEGORIES);
    uint64_t k = 1469598103934665603ull;
    k = hash_mix(k, &db->revision, sizeof db->revision);
    k = hash_mix(k, &v->style, sizeof v->style);
    k = hash_mix(k, &v->at, sizeof v->at);
    k = hash_mix(k, v->search, strlen(v->search));
    k = hash_mix(k, &v->type_mask, sizeof v->type_mask);
    k = hash_mix(k, &v->sort, sizeof v->sort);
    k = hash_mix(k, &v->desc, sizeof v->desc);
    k = hash_mix(k, &v->recursive, sizeof v->recursive);
    k = hash_mix(k, &v->category, sizeof v->category);
    k = hash_mix(k, &v->shelf_lib, sizeof v->shelf_lib);
    k = hash_mix(k, &nc, sizeof nc);
    uint64_t om = o ? o->type_mask : 0;
    k = hash_mix(k, &om, sizeof om);
    if (k == v->res_key) return;
    v->res_key = k;
    (void)app;
    AssetQuery q;
    asset_query_default(&q);
    q.text = v->search;
    q.sort = v->sort;
    q.descending = v->desc;
    q.type_mask = v->type_mask;
    if (om) q.type_mask = q.type_mask ? q.type_mask & om : om;
    bool searching = v->search[0] != '\0';
    if (v->style == ASSET_STYLE_SHELF) {
        q.recursive = true;
        if (v->shelf_lib >= 0) q.library_mask = 1u << v->shelf_lib;
        if (v->category == -2) q.favorites = true;
        else if (v->category >= 0 && v->category < nc) q.category = asset_category_get(cats[v->category])->id;
    } else if (v->at.source == SRC_FAVORITES) {
        q.favorites = true;
    } else if (v->at.source == SRC_COLLECTION) {
        q.collection = v->at.collection;
    } else if (v->at.lib >= 0) {
        q.library_mask = 1u << v->at.lib;
        q.folder = asset_db_folder_find(db, v->at.lib, v->at.folder);
        q.recursive = searching || v->recursive;
        if (q.folder < 0 && v->at.folder[0]) { // the folder went away (renamed, deleted): back to the root
            v->at.folder[0] = '\0';
            q.folder = asset_db_folder_find(db, v->at.lib, "");
        }
    }
    // The root of every library (no search) shows the libraries as folders only
    bool root = v->style == ASSET_STYLE_CONTENT && v->at.source == SRC_FOLDER && v->at.lib < 0 && !searching;
    int total = root ? 0 : asset_search(db, &q, NULL, 0, v->res_err, sizeof v->res_err);
    if (total < 0) {
        v->res_n = 0;
    } else {
        v->res_err[0] = '\0';
        if (total > v->res_cap) {
            int* r = realloc(v->res, sizeof(int) * (size_t)total);
            if (r) {
                v->res = r;
                v->res_cap = total;
            }
        }
        v->res_n = root ? 0 : asset_search(db, &q, v->res, v->res_cap, NULL, 0);
        if (v->res_n > v->res_cap) v->res_n = v->res_cap;
    }
    // Folder tiles (Unreal shows the subfolders first): the libraries at the root, else the folder's children
    v->sub_n = 0;
    if (v->style == ASSET_STYLE_CONTENT && v->at.source == SRC_FOLDER && !searching && v->show_folders) {
        int need = db->folder_count + 1;
        if (need > v->sub_cap) {
            int* s = realloc(v->subfolders, sizeof(int) * (size_t)need);
            if (!s) return;
            v->subfolders = s;
            v->sub_cap = need;
        }
        if (v->at.lib < 0) {
            for (int f = 0; f < db->folder_count; f++)
                if (db->folders[f].parent < 0) v->subfolders[v->sub_n++] = f;
        } else {
            int f = asset_db_folder_find(db, v->at.lib, v->at.folder);
            for (int c = f >= 0 ? db->folders[f].first_child : -1; c >= 0; c = db->folders[c].next_sibling)
                v->subfolders[v->sub_n++] = c;
        }
    }
}

static void select_all(View* v, AssetDB* db) {
    sel_clear(v);
    for (int i = 0; i < v->res_n; i++) sel_set(v, db->entries[v->res[i]].id, true);
}

// ---------------------------------------------------------------------------
// Pieces
// ---------------------------------------------------------------------------

static const AssetBrowserOpts* s_opts; // of the browser being drawn
static int s_drag_entry = -1;          // the asset being dragged (any browser)
static bool s_drop_taken;               // an ImGui target took the payload this frame

static size_t utf8_len(const char* p) {
    size_t n = 1;
    while (p[n] && ((unsigned char)p[n] & 0xC0) == 0x80) n++;
    return n;
}

// The text cut to width w with "..." (character widths summed once: O(length)).
static void ellipsize(const char* s, float w, char* out, size_t cap) {
    if (igCalcTextSize(s, NULL, false, -1).x <= w) {
        snprintf(out, cap, "%s", s);
        return;
    }
    float dots = igCalcTextSize("...", NULL, false, -1).x, x = 0;
    size_t i = 0, keep = 0;
    while (s[i]) {
        size_t n = utf8_len(s + i);
        x += igCalcTextSize(s + i, s + i + n, false, -1).x;
        if (x + dots > w) break;
        i += n;
        keep = i;
    }
    snprintf(out, cap, "%.*s...", (int)keep, s);
}

// Where a line of width w breaks: after the last space (or '_') that fits, else at the last character that fits.
static size_t line_break(const char* p, float w, bool* cut) {
    float x = 0;
    size_t i = 0, after_space = 0;
    while (p[i]) {
        size_t n = utf8_len(p + i);
        x += igCalcTextSize(p + i, p + i + n, false, -1).x;
        if (x > w) {
            *cut = true;
            return after_space ? after_space : (i ? i : n);
        }
        if (p[i] == ' ' || p[i] == '_') after_space = i + 1;
        i += n;
    }
    *cut = false;
    return i;
}

// The name in up to two lines (Unreal's tiles), cut with "..." when longer.
static void two_lines(ImDrawList* dl, const char* s, float x, float y, float w, ImU32 col, int lines) {
    float lh = igGetTextLineHeight();
    char line[256];
    const char* p = s;
    for (int l = 0; l < lines && *p; l++) {
        bool cut = false;
        size_t best = line_break(p, w, &cut);
        if (l == lines - 1 && cut) ellipsize(p, w, line, sizeof line);
        else snprintf(line, sizeof line, "%.*s", (int)best, p);
        float tw = igCalcTextSize(line, NULL, false, -1).x;
        ImDrawList_AddText_Vec2(dl, V2(x + (w - tw) * 0.5f, y + lh * (float)l), col, line, NULL);
        p += best;
        while (*p == ' ') p++;
    }
}

static const char* type_name(const AssetEntry* e) {
    const AssetType* t = asset_entry_type(e);
    return t ? TR(t->name) : TR("Desconhecido");
}

static void entry_tooltip(App* app, AssetDB* db, const AssetEntry* e) {
    if (!igBeginTooltip()) return;
    const AssetLibrary* l = &db->libs[e->library];
    igTextUnformatted(asset_str(db, e->name), NULL);
    igTextDisabled("%s", type_name(e));
    igSeparator();
    const char* cat = asset_str(db, e->catalog);
    igText("%s: %s%s%s", TR("Caminho"), l->name, cat[0] ? " / " : "", cat);
    char sz[32];
    asset_format_size(e->size, sz, sizeof sz);
    char date[32] = "";
    time_t t = (time_t)e->modified;
    struct tm* tm = localtime(&t);
    if (tm) strftime(date, sizeof date, "%Y-%m-%d %H:%M", tm);
    igText("%s: %s   %s: %s", TR("Tamanho"), sz, TR("Modificado"), date);
    const char* tags = asset_str(db, e->tags);
    if (tags[0]) igText("%s: %s", TR("Tags"), tags);
    const char* au = asset_str(db, e->author);
    if (au[0]) igText("%s: %s", TR("Autor"), au);
    const char* de = asset_entry_description(db, e);
    if (de && de[0]) {
        igPushTextWrapPos(igGetFontSize() * 24.0f);
        igTextUnformatted(de, NULL);
        igPopTextWrapPos();
    }
    int idx;
    AssetPack* p = asset_entry_record(db, e, &idx);
    if (p) {
        const PackAsset* a = &p->assets[idx];
        for (uint32_t m = 0; m < a->meta_count; m++) {
            const char* k = pack_str(p, p->metas[a->meta_first + m].key);
            if (!strcmp(k, "stamp")) continue;
            igTextDisabled("%s: %s", k, pack_str(p, p->metas[a->meta_first + m].value));
        }
        if (a->dep_count) igTextDisabled(TR("%u dependência(s)"), a->dep_count);
    }
    if (e->flags & ASSET_LOOSE) igTextDisabled("%s", TR("Arquivo solto da pasta da biblioteca"));
    if (e->flags & ASSET_FAVORITE) igTextDisabled("%s", TR("Favorito"));
    (void)app;
    igEndTooltip();
}

static void import_dialog(App* app, AssetDB* db, View* v) {
    char exts[512] = "";
    size_t n = 0;
    for (int t = 0; t < asset_type_count(); t++) {
        const AssetType* at = asset_type_get(t);
        if (!at->extensions) continue;
        n += (size_t)snprintf(exts + n, sizeof exts - n, "%s%s", n ? ";" : "", at->extensions);
        if (n >= sizeof exts) break;
    }
    static char files[64][1024];
    int count = platform_file_dialog_multi(app->window, TR("Arquivos de asset"), exts, files, 64);
    if (count <= 0) return;
    const char* paths[64];
    for (int i = 0; i < count; i++) paths[i] = files[i];
    int lib = v->at.lib >= 0 && asset_library_writable(db, v->at.lib) ? v->at.lib : app_assets_target(app, NULL);
    const char* folder = lib == v->at.lib ? v->at.folder : "";
    char err[256] = "";
    int added = asset_import_paths(db, lib, paths, count, folder, err, sizeof err);
    if (added) app_set_status(app, TR("%d asset(s) importados em %s"), added, db->libs[lib].name);
    else app_set_status(app, "%s", err[0] ? err : TR("Nenhum arquivo de um tipo de asset"));
}

static void import_paths(App* app, AssetDB* db, View* v, const char* const* paths, int count) {
    int lib = v->at.lib >= 0 && asset_library_writable(db, v->at.lib) ? v->at.lib : app_assets_target(app, NULL);
    const char* folder = lib == v->at.lib && v->at.source == SRC_FOLDER ? v->at.folder : "";
    char err[256] = "";
    int added = asset_import_paths(db, lib, paths, count, folder, err, sizeof err);
    if (added) app_set_status(app, TR("%d asset(s) importados em %s"), added, db->libs[lib].name);
    else app_set_status(app, "%s", err[0] ? err : TR("Nenhum arquivo de um tipo de asset"));
}

// Moves (same library) or copies (another one) the dragged asset, or the selection it belongs to, into a folder.
static void drop_on_folder(App* app, AssetDB* db, View* v, int entry, int lib, const char* folder) {
    int list[512], n = 0;
    if (sel_has(v, db->entries[entry].id))
        for (int i = 0; i < v->sel_n && n < 512; i++) {
            int e = asset_db_find(db, v->sel[i]);
            if (e >= 0) list[n++] = e;
        }
    else list[n++] = entry;
    char err[256] = "";
    int moved = 0, copied = 0;
    AssetId ids[512];
    for (int i = 0; i < n; i++) ids[i] = db->entries[list[i]].id;
    for (int i = 0; i < n; i++) {
        int e = asset_db_find(db, ids[i]);
        if (e < 0) continue;
        if (db->entries[e].library == lib) {
            if (asset_move(db, e, folder, err, sizeof err)) moved++;
        } else {
            int one = e;
            if (asset_migrate(db, &one, 1, lib, true, err, sizeof err) > 0) {
                copied++;
                int ne = asset_db_find(db, ids[i]); // the copy is found first in index order: move it into the folder
                for (int k = 0; k < db->entry_count; k++)
                    if (asset_hash_eq(db->entries[k].id, ids[i]) && db->entries[k].library == lib) ne = k;
                if (ne >= 0 && db->entries[ne].library == lib) asset_move(db, ne, folder, err, sizeof err);
            }
        }
    }
    if (moved || copied) app_set_status(app, TR("%d movido(s), %d copiado(s)"), moved, copied);
    else if (err[0]) app_set_status(app, "%s", err);
}

static bool accept_asset(AssetDB* db, int* entry) {
    if (!igBeginDragDropTarget()) return false;
    const ImGuiPayload* p = igAcceptDragDropPayload(ASSET_DRAG_PAYLOAD, 0);
    bool got = false;
    if (p && p->DataSize == (int)sizeof(AssetId)) {
        AssetId id;
        memcpy(&id, p->Data, sizeof id);
        *entry = asset_db_find(db, id);
        got = *entry >= 0;
        s_drop_taken = true;
    }
    igEndDragDropTarget();
    return got;
}

// --- The sources tree (Unreal's left panel) ------------------------------------------------------------------------------

static void folder_node(App* app, AssetDB* db, View* v, int f, int depth) {
    if (depth > 32) return;
    const AssetFolder* fo = &db->folders[f];
    const char* path = asset_str(db, fo->path);
    bool current = v->at.source == SRC_FOLDER && v->at.lib == fo->library && !strcmp(v->at.folder, path);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding;
    if (fo->first_child < 0) flags |= ImGuiTreeNodeFlags_Leaf;
    if (current) flags |= ImGuiTreeNodeFlags_Selected;
    if (fo->parent < 0) flags |= ImGuiTreeNodeFlags_DefaultOpen;
    // Keep the path to the current folder open
    if (v->sync_tree && v->at.lib == fo->library && path[0] && !strncmp(v->at.folder, path, strlen(path)) &&
        v->at.folder[strlen(path)] == '/')
        igSetNextItemOpen(true, ImGuiCond_Always);
    igPushID_Int(f);
    char label[200];
    snprintf(label, sizeof label, "      %s", asset_str(db, fo->name));
    bool open = igTreeNodeEx_Str(label, flags);
    ImVec2_c mn = igGetItemRectMin();
    float isz = icon_size(), fh = igGetFrameHeight();
    float ix = mn.x + igGetTreeNodeToLabelSpacing();
    IconId icon = fo->parent < 0 ? ICON_AS_LIBRARY : (current ? ICON_AS_FOLDER_OPEN : ICON_AS_FOLDER);
    ImU32 icol = fo->parent < 0 ? g_theme.icon : COL32(220, 180, 90, 255); // Unreal's folders are yellow
    icon_draw(igGetWindowDrawList(), icon, ix, mn.y + (fh - isz) * 0.5f, isz, icol);
    if (fo->total) {
        char cnt[16];
        snprintf(cnt, sizeof cnt, "%d", fo->total);
        ImVec2_c ts = igCalcTextSize(cnt, NULL, false, -1);
        ImVec2_c mx = igGetItemRectMax();
        ImDrawList_AddText_Vec2(igGetWindowDrawList(), V2(mx.x - ts.x - 4 * ui_s(), mn.y + (fh - ts.y) * 0.5f), g_theme.text_dim, cnt, NULL);
    }
    if (igIsItemClicked(ImGuiMouseButton_Left) && !igIsItemToggledOpen()) {
        go_folder(v, fo->library, path);
        app_assets_set_target(app, fo->library, path);
    }
    if (igIsItemClicked(ImGuiMouseButton_Right)) {
        v->ctx_folder = f;
        v->open_folder_ctx = true; // opened outside this row's ID scope, where the popup is drawn
    }
    int de;
    if (accept_asset(db, &de)) drop_on_folder(app, db, v, de, fo->library, path);
    if (v->rename_folder == f) {
        char out[128];
        if (ui_rename_field(v->rename_key, out, sizeof out)) {
            char np[640], err[160] = "";
            const char* slash = strrchr(path, '/');
            if (slash) snprintf(np, sizeof np, "%.*s/%s", (int)(slash - path), path, out);
            else snprintf(np, sizeof np, "%s", out);
            if (!asset_folder_rename(db, fo->library, path, np, err, sizeof err)) app_set_status(app, "%s", err);
            v->rename_folder = -1;
        } else if (!ui_rename_active()) v->rename_folder = -1;
    }
    if (open) {
        for (int c = db->folders[f].first_child; c >= 0; c = db->folders[c].next_sibling) folder_node(app, db, v, c, depth + 1);
        igTreePop();
    }
    igPopID();
}

static void sources_panel(App* app, AssetDB* db, View* v, float w, float h) {
    igBeginChild_Str("##sources", V2(w, h), ImGuiChildFlags_None, 0);
    float sc = ui_s();
    ImDrawList* dl = igGetWindowDrawList();
    // Favorites
    bool fav = v->at.source == SRC_FAVORITES;
    if (igSelectable_Bool("      ##favs", fav, 0, V2(0, igGetFrameHeight()))) go(v, (Place){ v->at.lib, "", SRC_FAVORITES, -1 });
    ImVec2_c mn = igGetItemRectMin();
    float isz = icon_size(), fh = igGetFrameHeight();
    icon_draw(dl, ICON_STAR, mn.x + 2 * sc, mn.y + (fh - isz) * 0.5f, isz, COL32(240, 200, 60, 255));
    char fl[96];
    snprintf(fl, sizeof fl, "%s (%d)", TR("Favoritos"), db->favorite_count);
    ImDrawList_AddText_Vec2(dl, V2(mn.x + isz + 8 * sc, mn.y + (fh - igGetTextLineHeight()) * 0.5f), g_theme.text, fl, NULL);
    igSeparatorText(TR("Bibliotecas"));
    for (int f = 0; f < db->folder_count; f++)
        if (db->folders[f].parent < 0) folder_node(app, db, v, f, 0);
    // Collections (Unreal's Collections panel)
    igSeparator();
    igAlignTextToFramePadding();
    igTextDisabled("%s", TR("Coleções"));
    igSameLine(igGetCursorPosX() + igGetContentRegionAvail().x - igGetFrameHeight(), 0);
    if (ui_icon_button("##colnew", ICON_ADD, false, TR("Nova coleção"))) {
        v->want_new_collection = true;
        snprintf(v->new_name, sizeof v->new_name, "%s", TR("Nova coleção"));
    }
    for (int c = 0; c < db->collection_count; c++) {
        igPushID_Int(c);
        bool cur = v->at.source == SRC_COLLECTION && v->at.collection == c;
        char lbl[96];
        snprintf(lbl, sizeof lbl, "      %s (%d)", db->collections[c].name, db->collections[c].count);
        if (igSelectable_Bool(lbl, cur, 0, V2(0, 0))) go(v, (Place){ v->at.lib, "", SRC_COLLECTION, c });
        ImVec2_c cm = igGetItemRectMin();
        float lh = igGetTextLineHeight();
        ImDrawList_AddCircleFilled(dl, V2(cm.x + 8 * sc, cm.y + lh * 0.5f), 4.5f * sc, db->collections[c].color, 12);
        int de;
        if (accept_asset(db, &de)) asset_collection_set(db, c, db->entries[de].id, true);
        if (igBeginPopupContextItem("##colctx", ImGuiPopupFlags_MouseButtonRight)) {
            if (ui_menu_item(ICON_TRASH, TR("Apagar coleção"), -1, false, true)) {
                asset_collection_remove(db, c);
                if (v->at.source == SRC_COLLECTION) v->at.source = SRC_FOLDER;
            }
            igEndPopup();
        }
        igPopID();
    }
    if (!db->collection_count) igTextDisabled("%s", TR("Nenhuma coleção"));
    v->sync_tree = false;
    // Folder context menu
    if (v->open_folder_ctx) {
        igOpenPopup_Str("##folder_ctx", ImGuiPopupFlags_None);
        v->open_folder_ctx = false;
    }
    if (igBeginPopup("##folder_ctx", 0)) {
        int f = v->ctx_folder;
        if (f >= 0 && f < db->folder_count) {
            const AssetFolder* fo = &db->folders[f];
            bool w = asset_library_writable(db, fo->library);
            if (ui_menu_item(ICON_AS_FOLDER, TR("Nova pasta..."), KM_AST_NEW_FOLDER, false, w)) {
                go_folder(v, fo->library, asset_str(db, fo->path));
                v->want_new_folder = true;
                snprintf(v->new_name, sizeof v->new_name, "%s", TR("Nova pasta"));
            }
            if (ui_menu_item(ICON_IMPORT, TR("Importar aqui..."), KM_AST_IMPORT, false, w)) {
                go_folder(v, fo->library, asset_str(db, fo->path));
                import_dialog(app, db, v);
            }
            if (fo->parent >= 0) {
                if (ui_menu_item(ICON_NONE, TR("Renomear"), KM_RENAME, false, w)) {
                    v->rename_folder = f;
                    v->rename_key = igGetID_Str("##folder_rename");
                    ImVec2_c p = igGetMousePos();
                    ui_rename_start(v->rename_key, asset_str(db, fo->name), p.x, p.y, 200 * sc);
                }
                if (ui_menu_item(ICON_TRASH, TR("Apagar pasta"), -1, false, w)) {
                    char err[160] = "";
                    if (!asset_folder_delete(db, fo->library, asset_str(db, fo->path), err, sizeof err)) app_set_status(app, "%s", err);
                }
            } else {
                igSeparator();
                if (ui_menu_item(ICON_LOOP, TR("Atualizar"), -1, false, true)) asset_db_refresh(db, fo->library);
                if (ui_menu_item(ICON_MODIFIER, TR("Compactar o pacote"), -1, false, w)) {
                    uint64_t saved = 0;
                    char err[160] = "", sz[32];
                    if (asset_library_compact(db, fo->library, &saved, err, sizeof err)) {
                        asset_format_size(saved, sz, sizeof sz);
                        app_set_status(app, TR("Pacote compactado: %s liberados"), sz);
                    } else app_set_status(app, "%s", err);
                }
                const AssetLibrary* l = &db->libs[fo->library];
                igSeparator();
                igTextDisabled("%s", l->path[0] ? l->path : TR("(dentro do programa)"));
                if (!l->writable) igTextDisabled("%s", TR("Somente leitura"));
                if (l->error[0]) igTextColored((ImVec4_c){ 1, 0.5f, 0.4f, 1 }, "%s", l->error);
                if (l->pack) {
                    PackStats st;
                    asset_pack_stats(l->pack, &st);
                    char a[32], b[32], c[32];
                    asset_format_size(st.file_size, a, sizeof a);
                    asset_format_size(st.raw_bytes, b, sizeof b);
                    asset_format_size(st.dead_bytes, c, sizeof c);
                    igTextDisabled(TR("Pacote: %s (%s de arquivos, %s livres)"), a, b, c);
                }
            }
        }
        igEndPopup();
    }
    igEndChild();
}

// --- Header pieces -------------------------------------------------------------------------------------------------------

static void breadcrumb(App* app, AssetDB* db, View* v) {
    float sc = ui_s();
    if (v->at.source == SRC_FAVORITES) {
        igAlignTextToFramePadding();
        igTextUnformatted(TR("Favoritos"), NULL);
        return;
    }
    if (v->at.source == SRC_COLLECTION) {
        igAlignTextToFramePadding();
        igText("%s: %s", TR("Coleção"), v->at.collection >= 0 && v->at.collection < db->collection_count ? db->collections[v->at.collection].name : "?");
        return;
    }
    igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, V2(4 * sc, igGetStyle()->FramePadding.y));
    if (igButton(TR("Todas##crumb_all"), V2(0, 0))) go_folder(v, -1, "");
    if (v->at.lib >= 0 && v->at.lib < db->lib_count) {
        igSameLine(0, 2 * sc);
        igTextDisabled(">");
        igSameLine(0, 2 * sc);
        char lb[96];
        snprintf(lb, sizeof lb, "%s##crumb_lib", db->libs[v->at.lib].name);
        if (igButton(lb, V2(0, 0))) go_folder(v, v->at.lib, "");
        const char* p = v->at.folder;
        int seg = 0;
        while (*p) {
            const char* s = strchr(p, '/');
            size_t n = s ? (size_t)(s - p) : strlen(p);
            igSameLine(0, 2 * sc);
            igTextDisabled(">");
            igSameLine(0, 2 * sc);
            char name[160], path[512];
            snprintf(name, sizeof name, "%.*s##crumb%d", (int)n, p, seg++);
            snprintf(path, sizeof path, "%.*s", (int)(p - v->at.folder + n), v->at.folder);
            if (igButton(name, V2(0, 0))) go_folder(v, v->at.lib, path);
            int de;
            if (accept_asset(db, &de)) drop_on_folder(app, db, v, de, v->at.lib, path);
            p += n;
            if (*p == '/') p++;
        }
    }
    igPopStyleVar(1);
}

static void filters_menu(View* v) {
    igTextDisabled("%s", TR("Tipos"));
    for (int t = 0; t < asset_type_count() && t < 64; t++) {
        const AssetType* at = asset_type_get(t);
        bool on = (v->type_mask >> t) & 1;
        if (ui_menu_item(at->icon, TR(at->name), -1, on, true)) v->type_mask ^= 1ull << t;
    }
    igSeparator();
    if (ui_menu_item(ICON_CLOSE, TR("Limpar filtros"), -1, false, v->type_mask != 0)) v->type_mask = 0;
}

static void sort_menu(View* v) {
    static const char* const names[ASSET_SORT_COUNT] = { N_("Nome"), N_("Tipo"), N_("Data de modificação"), N_("Tamanho") };
    for (int s = 0; s < ASSET_SORT_COUNT; s++)
        if (ui_menu_item(ICON_NONE, TR(names[s]), -1, v->sort == s, true)) v->sort = s;
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Decrescente"), -1, v->desc, true)) v->desc = !v->desc;
}

static void search_field(View* v, float w) {
    if (v->focus_search) {
        igSetKeyboardFocusHere(0);
        v->focus_search = false;
    }
    igSetNextItemWidth(w);
    igInputTextWithHint("##asearch", TR("Pesquisar (ex.: metal Type=Material -velho)"), v->search, sizeof v->search, 0, NULL, NULL);
    if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal))
        igSetTooltip("%s", TR("Palavras (sem acento/caixa), -palavra, \"frase\", A | B, ( ), NOT\n"
                              "Type=, Tag=, Name=, Path=, Author=, Lib=, Ext=, Fav=1, Collection=\n"
                              "+exato, começo..., ...fim, Size>2MB, width>=2048, triangles<5000"));
}

// The filter chips (Unreal's active filters): one per type of the mask; a click removes it.
static void chips(View* v, float max_w) {
    float sc = ui_s();
    float x0 = igGetCursorPosX(), used = 0;
    for (int t = 0; t < asset_type_count() && t < 64; t++) {
        if (!((v->type_mask >> t) & 1)) continue;
        const AssetType* at = asset_type_get(t);
        char lbl[96];
        snprintf(lbl, sizeof lbl, "%s  x##chip%d", TR(at->name), t);
        float w = igCalcTextSize(lbl, NULL, true, -1).x + 16 * sc;
        if (used + w > max_w) break;
        if (used > 0) igSameLine(0, 4 * sc);
        ImVec4_c col = { ((at->color) & 0xFF) / 255.0f * 0.6f, ((at->color >> 8) & 0xFF) / 255.0f * 0.6f,
                         ((at->color >> 16) & 0xFF) / 255.0f * 0.6f, 1.0f };
        igPushStyleColor_Vec4(ImGuiCol_Button, col);
        igPushStyleVar_Float(ImGuiStyleVar_FrameRounding, 10 * sc);
        if (igButton(lbl, V2(w, 0))) v->type_mask &= ~(1ull << t);
        igPopStyleVar(1);
        igPopStyleColor(1);
        used += w + 4 * sc;
    }
    (void)x0;
}

// ---------------------------------------------------------------------------
// The grid
// ---------------------------------------------------------------------------

static void context_menu(App* app, AssetDB* db, View* v) {
    if (!igBeginPopup("##asset_ctx", 0)) return;
    int e = asset_hash_zero(v->ctx_id) ? -1 : asset_db_find(db, v->ctx_id);
    if (e < 0 || e >= db->entry_count) {
        igEndPopup();
        return;
    }
    AssetEntry ent = db->entries[e];
    bool w = asset_library_writable(db, ent.library);
    const AssetType* t = asset_entry_type(&ent);
    igTextDisabled("%s", asset_str(db, ent.name));
    igSeparator();
    if (ui_menu_item(ICON_ADD, TR("Aplicar"), KM_AST_APPLY, false, t && t->apply)) {
        if (!(s_opts && s_opts->on_activate && s_opts->on_activate(app, e, s_opts->user))) app_asset_activate(app, e);
    }
    if (ui_menu_item(ICON_NONE, TR("Renomear"), KM_RENAME, false, w)) {
        v->rename_entry = e;
        v->rename_id = db->entries[e].id;
        v->rename_key = igGetID_Str("##asset_rename");
        ImVec2_c p = igGetMousePos();
        ui_rename_start(v->rename_key, asset_str(db, ent.name), p.x, p.y, 200 * ui_s());
    }
    bool fav = (ent.flags & ASSET_FAVORITE) != 0;
    if (ui_menu_item(ICON_STAR, fav ? TR("Tirar dos favoritos") : TR("Adicionar aos favoritos"), KM_AST_FAVORITE, fav, true))
        for (int i = 0; i < v->sel_n; i++) asset_set_favorite(db, v->sel[i], !fav);
    if (ui_begin_menu(ICON_COLLECTION, TR("Coleções"), true)) {
        for (int c = 0; c < db->collection_count; c++) {
            bool in = asset_collection_has(db, c, ent.id);
            if (ui_menu_item(ICON_NONE, db->collections[c].name, -1, in, true))
                for (int i = 0; i < v->sel_n; i++) asset_collection_set(db, c, v->sel[i], !in);
        }
        if (db->collection_count) igSeparator();
        if (ui_menu_item(ICON_ADD, TR("Nova coleção..."), -1, false, true)) {
            v->want_new_collection = true;
            snprintf(v->new_name, sizeof v->new_name, "%s", TR("Nova coleção"));
        }
        igEndMenu();
    }
    if (ui_begin_menu(ICON_AS_LIBRARY, TR("Copiar para (migrar)"), true)) {
        for (int l = 0; l < db->lib_count; l++) {
            if (l == ent.library || !asset_library_writable(db, l)) continue;
            if (ui_menu_item(ICON_AS_LIBRARY, db->libs[l].name, -1, false, true)) {
                int list[512], n = 0;
                for (int i = 0; i < v->sel_n && n < 512; i++) {
                    int k = asset_db_find(db, v->sel[i]);
                    if (k >= 0) list[n++] = k;
                }
                char err[160] = "";
                int c = asset_migrate(db, list, n, l, true, err, sizeof err);
                if (c) app_set_status(app, TR("%d asset(s) copiados com as dependências"), c);
                else app_set_status(app, "%s", err[0] ? err : TR("Já estão nessa biblioteca"));
            }
        }
        igEndMenu();
    }
    if (ui_menu_item(ICON_LOOP, TR("Recriar miniatura"), -1, false, asset_type_has_thumb(t))) {
        for (int i = 0; i < v->sel_n; i++) {
            app_assets_thumb_forget(app, v->sel[i]);
            app_assets_thumb_request(app, v->sel[i]);
            cell_drop(v->sel[i]);
        }
    }
    // Dependencies and the assets that use it (Unreal's Reference Viewer, one level)
    AssetId deps[32];
    int nd = asset_entry_dependencies(db, &ent, deps, 32);
    int refs[32];
    int nr = asset_entry_referencers(db, &ent, refs, 32);
    if (ui_begin_menu(ICON_CONSTRAINT, TR("Dependências e referências"), nd || nr)) {
        if (nd) igTextDisabled("%s", TR("Usa"));
        for (int i = 0; i < nd && i < 32; i++) {
            int k = asset_db_find(db, deps[i]);
            if (ui_menu_item(ICON_NONE, k >= 0 ? asset_str(db, db->entries[k].name) : TR("(faltando)"), -1, false, k >= 0) && k >= 0) {
                go_folder(v, db->entries[k].library, asset_str(db, db->entries[k].catalog));
                sel_clear(v);
                sel_set(v, db->entries[k].id, true);
            }
        }
        if (nr) igTextDisabled("%s", TR("Usado por"));
        for (int i = 0; i < nr && i < 32; i++)
            if (ui_menu_item(ICON_NONE, asset_str(db, db->entries[refs[i]].name), -1, false, true)) {
                go_folder(v, db->entries[refs[i]].library, asset_str(db, db->entries[refs[i]].catalog));
                sel_clear(v);
                sel_set(v, db->entries[refs[i]].id, true);
            }
        igEndMenu();
    }
    if (ui_menu_item(ICON_AS_FOLDER_OPEN, TR("Mostrar na pasta"), -1, false, true)) {
        go_folder(v, ent.library, asset_str(db, ent.catalog));
        sel_set(v, ent.id, true);
    }
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Apagar"), KM_AST_DELETE, false, w)) v->want_delete = true;
    igEndPopup();
}

typedef struct Tile {
    int entry, folder; // one of the two
    float x, y, w, h;
} Tile;

static void tile_click(App* app, AssetDB* db, View* v, int index, int entry, bool dbl) {
    ImGuiIO* io = igGetIO_Nil();
    AssetId id = db->entries[entry].id;
    if (io->KeyShift && v->anchor >= 0 && v->anchor < v->res_n) {
        if (!io->KeyCtrl) sel_clear(v);
        int a = v->anchor < index ? v->anchor : index, b = v->anchor < index ? index : v->anchor;
        for (int i = a; i <= b; i++) sel_set(v, db->entries[v->res[i]].id, true);
    } else if (io->KeyCtrl) {
        sel_set(v, id, !sel_has(v, id));
        v->anchor = index;
    } else if (sel_has(v, id) && v->sel_n > 1) { // may be the start of a drag of the selection
        v->press_id = id;
        v->press_x = io->MousePos.x;
        v->press_y = io->MousePos.y;
        v->anchor = index;
    } else {
        sel_clear(v);
        sel_set(v, id, true);
        v->anchor = index;
    }
    if (dbl && !(s_opts && s_opts->on_activate && s_opts->on_activate(app, entry, s_opts->user))) app_asset_activate(app, entry);
}

static void draw_grid(App* app, AssetDB* db, View* v, float w, float h) {
    ImGuiIO* io = igGetIO_Nil();
    float sc = ui_s();
    bool shelf = v->style == ASSET_STYLE_SHELF;
    igBeginChild_Str("##grid", V2(w, h), ImGuiChildFlags_None, 0);
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c origin = igGetCursorScreenPos();
    float avail = igGetContentRegionAvail().x;
    float lh = igGetTextLineHeight();
    float gap = (shelf ? 4.0f : 8.0f) * sc;
    float tw, th, ts; // tile size, thumbnail size
    int cols;
    int items = v->sub_n + v->res_n;
    if (v->list_view) {
        tw = avail;
        th = fmaxf(igGetFrameHeight(), 24.0f * sc);
        ts = th - 2 * sc;
        cols = 1;
    } else {
        ts = floorf(v->thumb * sc);
        tw = ts + (shelf ? 4 : 10) * sc;
        th = ts + (shelf ? lh + 6 * sc : 2 * lh + 12 * sc);
        cols = (int)((avail + gap) / (tw + gap));
        if (cols < 1) cols = 1;
        float extra = (avail - (float)cols * tw - (float)(cols - 1) * gap) / (float)cols; // spread the tiles
        tw += fmaxf(0.0f, fminf(extra, 24 * sc));
    }
    int rows = (items + cols - 1) / cols;
    float row_h = th + gap;
    float scroll = igGetScrollY(), view_h = igGetWindowHeight();
    int r0 = (int)(scroll / row_h) - 1, r1 = (int)((scroll + view_h) / row_h) + 1;
    if (r0 < 0) r0 = 0;
    if (r1 > rows) r1 = rows;
    bool grid_hovered = igIsWindowHovered(ImGuiHoveredFlags_None);
    bool any_tile_hovered = false;
    int hover_entry = -1;
    for (int r = r0; r < r1; r++)
        for (int c = 0; c < cols; c++) {
            int i = r * cols + c;
            if (i >= items) break;
            float x = origin.x + (float)c * (tw + gap), y = origin.y + (float)r * row_h;
            bool is_folder = i < v->sub_n;
            int f = is_folder ? v->subfolders[i] : -1;
            int ri = i - v->sub_n;
            int e = is_folder ? -1 : v->res[ri];
            // an action earlier in this loop rebuilt the index: the rest is drawn next frame
            if ((is_folder && f >= db->folder_count) || (!is_folder && e >= db->entry_count)) continue;
            igSetCursorScreenPos(V2(x, y));
            igPushID_Int(i);
            igInvisibleButton("##tile", V2(tw, th), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            bool hovered = igIsItemHovered(0), clicked = igIsItemClicked(ImGuiMouseButton_Left);
            bool dbl = hovered && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left);
            any_tile_hovered |= hovered;
            ImU32 bg = 0;
            if (is_folder) {
                const AssetFolder* fo = &db->folders[f];
                if (hovered) bg = g_theme.sel_soft;
                if (bg) ImDrawList_AddRectFilled(dl, V2(x, y), V2(x + tw, y + th), bg, 4 * sc, 0);
                float isz = v->list_view ? icon_size() : fminf(ts * 0.6f, 96 * sc);
                IconId icon = fo->parent < 0 ? ICON_AS_LIBRARY : ICON_AS_FOLDER;
                ImU32 col = fo->parent < 0 ? g_theme.icon : COL32(220, 180, 90, 255);
                if (v->list_view) {
                    icon_draw(dl, icon, x + 4 * sc, y + (th - isz) * 0.5f, isz, col);
                    ImDrawList_AddText_Vec2(dl, V2(x + isz + 12 * sc, y + (th - lh) * 0.5f), g_theme.text, asset_str(db, fo->name), NULL);
                } else {
                    icon_draw(dl, icon, x + (tw - isz) * 0.5f, y + (ts - isz) * 0.5f + 4 * sc, isz, col);
                    two_lines(dl, asset_str(db, fo->name), x + 2 * sc, y + ts + 4 * sc, tw - 4 * sc, g_theme.text, shelf ? 1 : 2);
                }
                if (dbl) go_folder(v, fo->library, asset_str(db, fo->path));
                int de;
                if (accept_asset(db, &de)) drop_on_folder(app, db, v, de, fo->library, asset_str(db, fo->path));
                igPopID();
                continue;
            }
            const AssetEntry* en = &db->entries[e];
            const AssetType* at = asset_entry_type(en);
            bool sel = sel_has(v, en->id);
            if (hovered) hover_entry = e;
            if (clicked) tile_click(app, db, v, ri, e, dbl);
            else if (dbl) tile_click(app, db, v, ri, e, true);
            if (hovered && igIsMouseReleased_Nil(ImGuiMouseButton_Left) && asset_hash_eq(v->press_id, en->id)) {
                float dx = io->MousePos.x - v->press_x, dy = io->MousePos.y - v->press_y;
                if (dx * dx + dy * dy < 16.0f) {
                    sel_clear(v);
                    sel_set(v, en->id, true);
                }
                v->press_id = (AssetId){ 0, 0 };
            }
            if (igIsItemClicked(ImGuiMouseButton_Right)) {
                if (!sel) {
                    sel_clear(v);
                    sel_set(v, en->id, true);
                }
                v->ctx_entry = e;
                v->ctx_id = en->id;
                v->open_asset_ctx = true;
            }
            // Drag source: the asset to the viewport, the Shader Editor, a slot or a folder
            if (igBeginDragDropSource(ImGuiDragDropFlags_None)) {
                igSetDragDropPayload(ASSET_DRAG_PAYLOAD, &en->id, sizeof en->id, ImGuiCond_Once);
                s_drag_entry = e;
                int cell = thumb_cell(app, db, en);
                ImVec2_c p = igGetCursorScreenPos();
                float ps = 64 * sc;
                igDummy(V2(ps, ps));
                if (cell >= 0) draw_cell(app, igGetWindowDrawList(), cell, p, V2(p.x + ps, p.y + ps));
                else if (at) icon_draw(igGetWindowDrawList(), at->icon, p.x + ps * 0.25f, p.y + ps * 0.25f, ps * 0.5f, g_theme.icon);
                igTextUnformatted(asset_str(db, en->name), NULL);
                igEndDragDropSource();
            }
            // Tile
            ImU32 tile_bg = sel ? theme_with_alpha(g_theme.sel, 0.45f) : (hovered ? g_theme.sel_soft : 0);
            if (!shelf && !v->list_view && !tile_bg) tile_bg = theme_with_alpha(g_theme.panel_bg, 0.9f);
            if (tile_bg) ImDrawList_AddRectFilled(dl, V2(x, y), V2(x + tw, y + th), tile_bg, 4 * sc, 0);
            float tx = v->list_view ? x + 2 * sc : x + (tw - ts) * 0.5f, ty = v->list_view ? y + 1 * sc : y + (shelf ? 2 : 4) * sc;
            ImDrawList_AddRectFilled(dl, V2(tx, ty), V2(tx + ts, ty + ts), COL32(30, 30, 30, 255), 3 * sc, 0);
            int cell = thumb_cell(app, db, en);
            if (cell < 0 || !draw_cell(app, dl, cell, V2(tx, ty), V2(tx + ts, ty + ts))) {
                float isz = fmaxf(ts * 0.45f, icon_size());
                if (at) icon_draw(dl, at->icon, tx + (ts - isz) * 0.5f, ty + (ts - isz) * 0.5f, isz, theme_with_alpha(g_theme.icon, 0.8f));
            }
            if (!shelf && at && !v->list_view) // Unreal's colored strip of the asset type
                ImDrawList_AddRectFilled(dl, V2(tx, ty + ts - 3 * sc), V2(tx + ts, ty + ts), at->color, 0, 0);
            if (sel) ImDrawList_AddRect(dl, V2(tx - 1, ty - 1), V2(tx + ts + 1, ty + ts + 1), g_theme.sel, 3 * sc, 2 * sc, 0);
            if (en->flags & ASSET_FAVORITE || hovered) { // star: favorite (a click toggles it)
                float s2 = 14 * sc;
                float sx = (v->list_view ? x + tw - s2 - 6 * sc : tx + ts - s2 - 2 * sc), sy = v->list_view ? y + (th - s2) * 0.5f : ty + 2 * sc;
                bool on = en->flags & ASSET_FAVORITE;
                icon_draw(dl, ICON_STAR, sx, sy, s2, on ? COL32(240, 200, 60, 255) : theme_with_alpha(g_theme.text, 0.5f));
                ImVec2_c m = io->MousePos;
                if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && m.x >= sx && m.x < sx + s2 && m.y >= sy && m.y < sy + s2)
                    asset_set_favorite(db, en->id, !on);
            }
            if (v->list_view) {
                float nx = tx + ts + 8 * sc;
                ImDrawList_AddText_Vec2(dl, V2(nx, y + (th - lh) * 0.5f), g_theme.text, asset_str(db, en->name), NULL);
                float col2 = x + fmaxf(tw * 0.45f, 200 * sc), col3 = x + fmaxf(tw * 0.65f, 330 * sc), col4 = x + fmaxf(tw * 0.8f, 430 * sc);
                ImDrawList_AddText_Vec2(dl, V2(col2, y + (th - lh) * 0.5f), at ? at->color | 0xFF000000u : g_theme.text_dim, type_name(en), NULL);
                char sz[32];
                asset_format_size(en->size, sz, sizeof sz);
                ImDrawList_AddText_Vec2(dl, V2(col3, y + (th - lh) * 0.5f), g_theme.text_dim, sz, NULL);
                const char* cat = asset_str(db, en->catalog);
                char loc[300];
                snprintf(loc, sizeof loc, "%s%s%s", db->libs[en->library].name, cat[0] ? " / " : "", cat);
                if (col4 + 40 * sc < x + tw) ImDrawList_AddText_Vec2(dl, V2(col4, y + (th - lh) * 0.5f), g_theme.text_dim, loc, NULL);
            } else {
                two_lines(dl, asset_str(db, en->name), x + 2 * sc, ty + ts + 3 * sc, tw - 4 * sc, sel ? g_theme.text_on_sel : g_theme.text,
                          shelf ? 1 : 2);
            }
            // Rename in place
            if (v->rename_entry >= 0 && asset_hash_eq(v->rename_id, en->id)) {
                char out[128];
                if (ui_rename_field(v->rename_key, out, sizeof out)) {
                    char err[160] = "";
                    if (!asset_rename(db, e, out, err, sizeof err)) app_set_status(app, "%s", err);
                    v->rename_entry = -1;
                } else if (!ui_rename_active()) v->rename_entry = -1;
            }
            igPopID();
        }
    // The full height, so the scroll bar knows it
    igSetCursorScreenPos(V2(origin.x, origin.y + (float)rows * row_h));
    igDummy(V2(1, 1));
    // Hover tooltip (after a moment, as Unreal's)
    if (hover_entry != v->last_hover_entry) {
        v->last_hover_entry = hover_entry;
        v->hover_since = tl_time_seconds();
    } else if (hover_entry >= 0 && hover_entry < db->entry_count && tl_time_seconds() - v->hover_since > 0.6 &&
               !igIsMouseDragging(ImGuiMouseButton_Left, -1))
        entry_tooltip(app, db, &db->entries[hover_entry]);
    // A click on the empty grid clears the selection; a right click opens the grid's menu
    if (grid_hovered && !any_tile_hovered) {
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !io->KeyCtrl && !io->KeyShift) sel_clear(v);
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) igOpenPopup_Str("##grid_ctx", ImGuiPopupFlags_None);
    }
    // Wheel with Ctrl: thumbnail size (Unreal's)
    if (grid_hovered && io->KeyCtrl && io->MouseWheel != 0.0f) {
        v->thumb = fminf(fmaxf(v->thumb + io->MouseWheel * 12.0f, 40.0f), 256.0f);
        io->MouseWheel = 0.0f;
    }
    if (!items) {
        const char* msg = v->res_err[0] ? v->res_err : (v->search[0] ? TR("Nenhum asset encontrado") : TR("Pasta vazia: arraste arquivos para cá ou use Importar"));
        ImVec2_c ts2 = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(origin.x + (avail - ts2.x) * 0.5f, origin.y + 40 * sc), v->res_err[0] ? COL32(240, 120, 90, 255) : g_theme.text_dim, msg, NULL);
    }
    // An object dragged from the Outliner into the grid becomes an asset of this folder (Unreal: an actor dragged into
    // the Content Browser)
    ImVec2_c wp = igGetWindowPos(), wsz = igGetWindowSize();
    ImRect_c bb = { wp, V2(wp.x + wsz.x, wp.y + wsz.y) };
    if (igBeginDragDropTargetCustom(bb, igGetID_Str("##griddrop"))) {
        const ImGuiPayload* p = igAcceptDragDropPayload("TL_OBJECT", 0);
        if (p && p->DataSize == (int)sizeof(int)) {
            int obj = *(const int*)p->Data;
            if (obj >= 0 && obj < app->scene.object_count && app->mode == MODE_OBJECT) {
                if (!app->scene.objects[obj].selected) app_set_object_selection(app, obj, false);
                if (v->at.lib >= 0 && v->at.source == SRC_FOLDER) app_assets_set_target(app, v->at.lib, v->at.folder);
                app_assets_mark_selected(app);
            }
        }
        igEndDragDropTarget();
    }
    if (v->open_asset_ctx) { // outside the tiles' ID scope, where context_menu draws it
        igOpenPopup_Str("##asset_ctx", ImGuiPopupFlags_None);
        v->open_asset_ctx = false;
    }
    context_menu(app, db, v);
    if (igBeginPopup("##grid_ctx", 0)) {
        bool w = v->at.lib >= 0 && asset_library_writable(db, v->at.lib) && v->at.source == SRC_FOLDER;
        if (ui_menu_item(ICON_AS_FOLDER, TR("Nova pasta..."), KM_AST_NEW_FOLDER, false, w)) {
            v->want_new_folder = true;
            snprintf(v->new_name, sizeof v->new_name, "%s", TR("Nova pasta"));
        }
        if (ui_menu_item(ICON_IMPORT, TR("Importar..."), KM_AST_IMPORT, false, true)) import_dialog(app, db, v);
        if (ui_menu_item(ICON_ADD, TR("Marcar a seleção como asset"), -1, false, app->scene.object_count > 0)) {
            if (w) app_assets_set_target(app, v->at.lib, v->at.folder);
            app_assets_mark_selected(app);
        }
        igSeparator();
        if (ui_menu_item(ICON_LOOP, TR("Atualizar"), -1, false, v->at.lib >= 0)) asset_db_refresh(db, v->at.lib);
        if (ui_menu_item(ICON_NONE, TR("Selecionar tudo"), KM_AST_SELECT_ALL, false, v->res_n > 0)) select_all(v, db);
        igEndPopup();
    }
    igEndChild();
}

// The details of the selected asset (Unreal's asset tooltip, as a panel): its thumbnail, name, type, place, size,
// date and metadata; tags, author and description edited in place (one write to the pack when a field is left).
static void details_panel(App* app, AssetDB* db, View* v, float w, float h) {
    igBeginChild_Str("##details", V2(w, h), ImGuiChildFlags_Borders, 0);
    float sc = ui_s();
    int e = v->sel_n == 1 ? asset_db_find(db, v->sel[0]) : -1;
    if (e < 0) {
        igTextDisabled("%s", v->sel_n ? TR("Vários assets selecionados") : TR("Selecione um asset para ver os detalhes"));
        igEndChild();
        return;
    }
    const AssetEntry* en = &db->entries[e];
    if (!asset_hash_eq(v->ed_id, en->id)) { // a new selection: the fields from the asset
        v->ed_id = en->id;
        snprintf(v->ed_name, sizeof v->ed_name, "%s", asset_str(db, en->name));
        snprintf(v->ed_tags, sizeof v->ed_tags, "%s", asset_str(db, en->tags));
        snprintf(v->ed_author, sizeof v->ed_author, "%s", asset_str(db, en->author));
        snprintf(v->ed_desc, sizeof v->ed_desc, "%s", asset_entry_description(db, en));
    }
    bool w_ok = asset_library_writable(db, en->library);
    float ts = fminf(w - 16 * sc, 160 * sc);
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    float x0 = p.x + (igGetContentRegionAvail().x - ts) * 0.5f;
    ImDrawList_AddRectFilled(dl, V2(x0, p.y), V2(x0 + ts, p.y + ts), COL32(30, 30, 30, 255), 4 * sc, 0);
    int cell = thumb_cell(app, db, en);
    const AssetType* at = asset_entry_type(en);
    if (cell < 0 || !draw_cell(app, dl, cell, V2(x0, p.y), V2(x0 + ts, p.y + ts))) {
        if (at) icon_draw(dl, at->icon, x0 + ts * 0.3f, p.y + ts * 0.3f, ts * 0.4f, g_theme.icon);
    }
    igDummy(V2(ts, ts + 4 * sc));
    en = &db->entries[e];
    char err[160] = "";
    igBeginDisabled(!w_ok);
    ui_prop_label(TR("Nome"));
    igSetNextItemWidth(-1);
    igInputText("##dname", v->ed_name, sizeof v->ed_name, 0, NULL, NULL);
    if (igIsItemDeactivatedAfterEdit() && strcmp(v->ed_name, asset_str(db, en->name)) && v->ed_name[0]) {
        if (!asset_rename(db, e, v->ed_name, err, sizeof err)) app_set_status(app, "%s", err);
        v->ed_id = (AssetId){ 0, 0 };
        igEndDisabled();
        igEndChild();
        return;
    }
    igEndDisabled();
    ui_prop_label(TR("Tipo"));
    igTextUnformatted(type_name(en), NULL);
    ui_prop_label(TR("Biblioteca"));
    igTextUnformatted(db->libs[en->library].name, NULL);
    const char* cat = asset_str(db, en->catalog);
    ui_prop_label(TR("Pasta"));
    igTextUnformatted(cat[0] ? cat : "/", NULL);
    char sz[32], date[32] = "";
    asset_format_size(en->size, sz, sizeof sz);
    time_t t = (time_t)en->modified;
    struct tm* tm = localtime(&t);
    if (tm) strftime(date, sizeof date, "%Y-%m-%d %H:%M", tm);
    ui_prop_label(TR("Tamanho"));
    igTextUnformatted(sz, NULL);
    ui_prop_label(TR("Modificado"));
    igTextUnformatted(date, NULL);
    bool fav = (en->flags & ASSET_FAVORITE) != 0;
    if (ui_prop_check(TR("Favorito"), &fav)) asset_set_favorite(db, en->id, fav);
    igSeparator();
    igBeginDisabled(!w_ok);
    ui_prop_label(TR("Tags"));
    igSetNextItemWidth(-1);
    igInputTextWithHint("##dtags", TR("separadas por vírgula"), v->ed_tags, sizeof v->ed_tags, 0, NULL, NULL);
    bool commit_tags = igIsItemDeactivatedAfterEdit();
    ui_prop_label(TR("Autor"));
    igSetNextItemWidth(-1);
    igInputText("##dauthor", v->ed_author, sizeof v->ed_author, 0, NULL, NULL);
    bool commit_info = igIsItemDeactivatedAfterEdit();
    igTextDisabled("%s", TR("Descrição"));
    igInputTextMultiline("##ddesc", v->ed_desc, sizeof v->ed_desc, V2(-1, 70 * sc), 0, NULL, NULL);
    commit_info |= igIsItemDeactivatedAfterEdit();
    igEndDisabled();
    if (commit_tags && !asset_set_tags(db, e, v->ed_tags, err, sizeof err)) app_set_status(app, "%s", err);
    if (commit_info && !asset_set_info(db, e, v->ed_author, v->ed_desc, err, sizeof err)) app_set_status(app, "%s", err);
    // Metadata and dependencies
    int idx;
    AssetPack* pk = asset_entry_record(db, &db->entries[e < db->entry_count ? e : 0], &idx);
    if (pk && e < db->entry_count) {
        const PackAsset* a = &pk->assets[idx];
        if (a->meta_count) igSeparator();
        for (uint32_t m = 0; m < a->meta_count; m++) {
            const char* k = pack_str(pk, pk->metas[a->meta_first + m].key);
            if (!strcmp(k, "stamp")) continue;
            ui_prop_label(k);
            igTextUnformatted(pack_str(pk, pk->metas[a->meta_first + m].value), NULL);
        }
        if (a->dep_count) {
            igSeparator();
            igTextDisabled(TR("%u dependência(s)"), a->dep_count);
            for (uint32_t d = 0; d < a->dep_count && d < 16; d++) {
                int k = asset_db_find(db, pk->deps[a->dep_first + d]);
                igBulletText("%s", k >= 0 ? asset_str(db, db->entries[k].name) : TR("(faltando)"));
            }
        }
    }
    igEndChild();
}

// --- Dialogs ---------------------------------------------------------------------------------------------------------

static void dialogs(App* app, AssetDB* db, View* v) {
    float sc = ui_s();
    if (v->want_new_folder) {
        igOpenPopup_Str("##new_folder", ImGuiPopupFlags_None);
        v->want_new_folder = false;
    }
    if (v->want_new_collection) {
        igOpenPopup_Str("##new_collection", ImGuiPopupFlags_None);
        v->want_new_collection = false;
    }
    if (v->want_delete) {
        igOpenPopup_Str("##asset_delete", ImGuiPopupFlags_None);
        v->want_delete = false;
    }
    igSetNextWindowSize(V2(320 * sc, 0), ImGuiCond_Always);
    if (igBeginPopup("##new_folder", 0)) {
        igSeparatorText(TR("Nova pasta"));
        if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
        igSetNextItemWidth(-1);
        bool enter = igInputText("##nf", v->new_name, sizeof v->new_name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
        if ((ui_button(TR("Criar"), ICON_NONE, igGetContentRegionAvail().x) || enter) && v->new_name[0] && v->at.lib >= 0) {
            char path[700], err[160] = "";
            if (v->at.folder[0]) snprintf(path, sizeof path, "%s/%s", v->at.folder, v->new_name);
            else snprintf(path, sizeof path, "%s", v->new_name);
            if (strchr(v->new_name, '/') || !asset_folder_add(db, v->at.lib, path, err, sizeof err))
                app_set_status(app, "%s", err[0] ? err : TR("Nome inválido"));
            else go_folder(v, v->at.lib, path);
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
    igSetNextWindowSize(V2(320 * sc, 0), ImGuiCond_Always);
    if (igBeginPopup("##new_collection", 0)) {
        igSeparatorText(TR("Nova coleção"));
        if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
        igSetNextItemWidth(-1);
        bool enter = igInputText("##nc", v->new_name, sizeof v->new_name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
        if ((ui_button(TR("Criar"), ICON_NONE, igGetContentRegionAvail().x) || enter) && v->new_name[0]) {
            int c = asset_collection_add(db, v->new_name);
            for (int i = 0; c >= 0 && i < v->sel_n; i++) asset_collection_set(db, c, v->sel[i], true);
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
    igSetNextWindowSize(V2(360 * sc, 0), ImGuiCond_Always);
    if (igBeginPopup("##asset_delete", 0)) {
        igSeparatorText(TR("Apagar assets"));
        int loose = 0, ro = 0;
        for (int i = 0; i < v->sel_n; i++) {
            int e = asset_db_find(db, v->sel[i]);
            if (e < 0) continue;
            loose += (db->entries[e].flags & ASSET_LOOSE) != 0;
            ro += !asset_library_writable(db, db->entries[e].library);
        }
        igText(TR("Apagar %d asset(s)?"), v->sel_n);
        if (loose) igTextDisabled(TR("%d arquivo(s) solto(s) vão para a Lixeira"), loose);
        if (ro) igTextDisabled(TR("%d em biblioteca somente leitura ficam"), ro);
        if (ui_button(TR("Apagar"), ICON_TRASH, igGetContentRegionAvail().x * 0.5f)) {
            AssetId ids[1024];
            int n = v->sel_n < 1024 ? v->sel_n : 1024, done = 0;
            memcpy(ids, v->sel, sizeof ids[0] * (size_t)n);
            char err[160] = "";
            for (int i = 0; i < n; i++) {
                int e = asset_db_find(db, ids[i]);
                if (e >= 0 && asset_library_writable(db, db->entries[e].library) && asset_delete(db, e, err, sizeof err)) done++;
            }
            sel_clear(v);
            app_set_status(app, err[0] && !done ? err : TR("%d asset(s) apagados"), done);
            igCloseCurrentPopup();
        }
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Cancelar"), ICON_NONE, igGetContentRegionAvail().x)) igCloseCurrentPopup();
        igEndPopup();
    }
}

// --- Keys --------------------------------------------------------------------------------------------------------------

static void keys(App* app, AssetDB* db, View* v) {
    ImGuiIO* io = igGetIO_Nil();
    if (io->WantTextInput || ui_menu_open() || app->keymap_capturing) return;
    if (input_action(app, KM_AST_SEARCH)) v->focus_search = true;
    if (input_action(app, KM_AST_SELECT_ALL)) select_all(v, db);
    if (input_action(app, KM_AST_DESELECT_ALL)) sel_clear(v);
    if (input_action(app, KM_AST_UP)) go_up(v);
    if (input_action(app, KM_AST_BACK)) go_back(v);
    if (input_action(app, KM_AST_FORWARD)) go_forward(v);
    if (input_action(app, KM_AST_DELETE) && v->sel_n) v->want_delete = true;
    if (input_action(app, KM_AST_IMPORT)) import_dialog(app, db, v);
    if (input_action(app, KM_AST_SAVE)) {
        char err[160] = "";
        app_set_status(app, "%s", asset_db_flush(db, err, sizeof err) ? TR("Bibliotecas salvas") : err);
    }
    if (input_action(app, KM_AST_NEW_FOLDER) && v->at.lib >= 0 && asset_library_writable(db, v->at.lib)) {
        v->want_new_folder = true;
        snprintf(v->new_name, sizeof v->new_name, "%s", TR("Nova pasta"));
    }
    if (input_action(app, KM_AST_FAVORITE) && v->sel_n) {
        bool on = !asset_is_favorite(db, v->sel[0]);
        for (int i = 0; i < v->sel_n; i++) asset_set_favorite(db, v->sel[i], on);
    }
    if (input_action(app, KM_AST_APPLY) && v->sel_n) {
        int e = asset_db_find(db, v->sel[0]);
        if (e >= 0 && !(s_opts && s_opts->on_activate && s_opts->on_activate(app, e, s_opts->user))) app_asset_activate(app, e);
    }
    if (input_action(app, KM_RENAME) && v->sel_n) {
        int e = asset_db_find(db, v->sel[0]);
        if (e >= 0 && asset_library_writable(db, db->entries[e].library)) {
            v->rename_entry = e;
            v->rename_id = db->entries[e].id;
            v->rename_key = igGetID_Str("##asset_rename");
            ImVec2_c p = io->MousePos;
            ui_rename_start(v->rename_key, asset_str(db, db->entries[e].name), p.x, p.y, 200 * ui_s());
        }
    }
}

// ---------------------------------------------------------------------------
// The two styles
// ---------------------------------------------------------------------------

static void footer(App* app, AssetDB* db, View* v) {
    float sc = ui_s();
    igAlignTextToFramePadding();
    char info[160];
    snprintf(info, sizeof info, TR("%d itens (%d selecionados)"), v->res_n, v->sel_n);
    igTextDisabled("%s", info);
    int pending = app_assets_thumbs_pending(app);
    if (pending) {
        igSameLine(0, 12 * sc);
        igTextDisabled(TR("Miniaturas: %d"), pending);
    }
    float right = igGetContentRegionAvail().x;
    float bw = igGetFrameHeight();
    float slider = 110 * sc;
    igSameLine(igGetCursorPosX() + right - slider - 2 * bw - 12 * sc, 0);
    if (ui_icon_button("##vgrid", ICON_AS_GRID, !v->list_view, TR("Grade"))) v->list_view = false;
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##vlist", ICON_AS_LIST, v->list_view, TR("Lista"))) v->list_view = true;
    igSameLine(0, 8 * sc);
    igSetNextItemWidth(slider);
    ui_slider_float("##thumbsz", &v->thumb, 40.0f, 256.0f, "%.0f px");
    (void)db;
}

static void content_style(App* app, AssetDB* db, View* v, float w, float h, const AssetBrowserOpts* o) {
    float sc = ui_s();
    // Row 1: Add, Import, Save; back / forward / up; breadcrumb
    if (!o || !o->hide_header) {
        ui_editor_button(app);
        igSameLine(0, 8 * sc);
    }
    if (ui_dropdown_button("##addbtn", ICON_ADD, TR("Adicionar"), 0)) igOpenPopup_Str("##add_menu", ImGuiPopupFlags_None);
    if (igBeginPopup("##add_menu", 0)) {
        bool wr = v->at.lib >= 0 && asset_library_writable(db, v->at.lib) && v->at.source == SRC_FOLDER;
        if (ui_menu_item(ICON_AS_FOLDER, TR("Nova pasta..."), KM_AST_NEW_FOLDER, false, wr)) {
            v->want_new_folder = true;
            snprintf(v->new_name, sizeof v->new_name, "%s", TR("Nova pasta"));
        }
        if (ui_menu_item(ICON_IMPORT, TR("Importar arquivos..."), KM_AST_IMPORT, false, true)) import_dialog(app, db, v);
        igSeparator();
        if (wr) app_assets_set_target(app, v->at.lib, v->at.folder);
        if (ui_menu_item(ICON_OBJECT, TR("Objetos selecionados"), -1, false, scene_selected_count(&app->scene) > 0))
            app_assets_mark_selected(app);
        Scene* s = &app->scene;
        int mi = s->active >= 0 && s->active < s->object_count ? object_active_material(s, &s->objects[s->active]) : -1;
        if (ui_menu_item(ICON_MATERIAL, TR("Material ativo"), -1, false, mi >= 0)) app_assets_mark_material(app, mi);
        if (ui_menu_item(ICON_POSE, TR("Pose atual"), -1, false, app->mode == MODE_POSE)) app_assets_mark_pose(app);
        igEndPopup();
    }
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Importar"), ICON_IMPORT, 0)) import_dialog(app, db, v);
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Salvar tudo"), ICON_FILE_SAVE, 0)) {
        char err[160] = "";
        app_set_status(app, "%s", asset_db_flush(db, err, sizeof err) ? TR("Bibliotecas salvas") : err);
    }
    igSameLine(0, 12 * sc);
    if (ui_icon_button("##back", ICON_PREV_KEY, false, TR("Voltar"))) go_back(v);
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##fwd", ICON_NEXT_KEY, false, TR("Avançar"))) go_forward(v);
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##up", ICON_TRIA_UP, false, TR("Pasta de cima"))) go_up(v);
    igSameLine(0, 10 * sc);
    breadcrumb(app, db, v);
    igSameLine(0, 0);
    float rx = igGetCursorPosX() + igGetContentRegionAvail().x - igGetFrameHeight() * 3 - 8 * sc;
    if (rx > igGetCursorPosX()) {
        igSameLine(rx, 0);
        if (ui_icon_button("##tree", ICON_EDITOR_OUTLINER, !v->hide_tree, TR("Painel de fontes"))) v->hide_tree = !v->hide_tree;
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##details", ICON_INFO, v->show_details, TR("Detalhes"))) v->show_details = !v->show_details;
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##settings", ICON_PREFERENCES, false, TR("Configurações"))) igOpenPopup_Str("##asettings", ImGuiPopupFlags_None);
    }
    if (igBeginPopup("##asettings", 0)) {
        if (ui_menu_item(ICON_AS_FOLDER, TR("Mostrar pastas"), -1, v->show_folders, true)) v->show_folders = !v->show_folders;
        if (ui_menu_item(ICON_NONE, TR("Incluir subpastas"), -1, v->recursive, true)) v->recursive = !v->recursive;
        if (ui_menu_item(ICON_AS_LIST, TR("Lista"), -1, v->list_view, true)) v->list_view = !v->list_view;
        igSeparator();
        if (ui_menu_item(ICON_NONE, TR("Estilo Shelf (Substance)"), -1, false, true)) v->style = ASSET_STYLE_SHELF;
        igEndPopup();
    }
    // Row 2 (inside the main panel): filters, chips, search, sort
    ImVec2_c avail = igGetContentRegionAvail();
    float tree_w = v->hide_tree ? 0.0f : fminf(fmaxf(v->tree_w * sc, 120 * sc), avail.x * 0.5f);
    float body_h = avail.y;
    if (tree_w > 0) {
        sources_panel(app, db, v, tree_w, body_h);
        igSameLine(0, 0);
        // Splitter
        igInvisibleButton("##split", V2(6 * sc, body_h), 0);
        if (igIsItemHovered(0) || igIsItemActive()) igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (igIsItemActive()) v->tree_w = fmaxf(120.0f, v->tree_w + igGetIO_Nil()->MouseDelta.x / sc);
        igSameLine(0, 0);
    }
    float mw = igGetContentRegionAvail().x;
    igBeginChild_Str("##main", V2(mw, body_h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    if (ui_dropdown_button("##filters", ICON_AS_FILTER, TR("Filtros"), 0)) igOpenPopup_Str("##filters_menu", ImGuiPopupFlags_None);
    if (igBeginPopup("##filters_menu", 0)) {
        filters_menu(v);
        igEndPopup();
    }
    igSameLine(0, 6 * sc);
    float sort_w = 120 * sc;
    float search_w = fmaxf(igGetContentRegionAvail().x * 0.45f, 140 * sc);
    chips(v, igGetContentRegionAvail().x - search_w - sort_w - 16 * sc);
    igSameLine(0, 6 * sc);
    search_field(v, igGetContentRegionAvail().x - sort_w - 6 * sc);
    igSameLine(0, 6 * sc);
    static const char* const sort_names[ASSET_SORT_COUNT] = { N_("Nome"), N_("Tipo"), N_("Data de modificação"), N_("Tamanho") };
    char sl[64];
    snprintf(sl, sizeof sl, "%s%s##sort", TR(sort_names[v->sort]), v->desc ? " v" : "");
    if (ui_dropdown_button("##sortbtn", ICON_NONE, sl, sort_w)) igOpenPopup_Str("##sort_menu", ImGuiPopupFlags_None);
    if (igBeginPopup("##sort_menu", 0)) {
        sort_menu(v);
        igEndPopup();
    }
    float grid_h = fmaxf(igGetContentRegionAvail().y - igGetFrameHeight() - 4 * sc, 20.0f);
    float gw = igGetContentRegionAvail().x;
    float dw = v->show_details ? fminf(280 * sc, gw * 0.45f) : 0.0f;
    draw_grid(app, db, v, gw - (dw > 0 ? dw + 4 * sc : 0.0f), grid_h);
    if (dw > 0) {
        igSameLine(0, 4 * sc);
        details_panel(app, db, v, dw, grid_h);
    }
    footer(app, db, v);
    igEndChild();
    (void)w;
    (void)h;
}

static void shelf_style(App* app, AssetDB* db, View* v, float w, float h, const AssetBrowserOpts* o) {
    float sc = ui_s();
    if (!o || !o->hide_header) {
        ui_editor_button(app);
        igSameLine(0, 8 * sc);
    }
    // Library filter, search, type filter (the shelf's top bar)
    char ll[96];
    snprintf(ll, sizeof ll, "%s##shelflib", v->shelf_lib >= 0 && v->shelf_lib < db->lib_count ? db->libs[v->shelf_lib].name : TR("Todas as bibliotecas"));
    if (ui_dropdown_button("##shelf_lib", ICON_AS_LIBRARY, ll, 170 * sc)) igOpenPopup_Str("##shelf_lib_menu", ImGuiPopupFlags_None);
    if (igBeginPopup("##shelf_lib_menu", 0)) {
        if (ui_menu_item(ICON_NONE, TR("Todas as bibliotecas"), -1, v->shelf_lib < 0, true)) v->shelf_lib = -1;
        for (int l = 0; l < db->lib_count; l++)
            if (ui_menu_item(ICON_AS_LIBRARY, db->libs[l].name, -1, v->shelf_lib == l, true)) v->shelf_lib = l;
        igEndPopup();
    }
    igSameLine(0, 6 * sc);
    if (ui_icon_button("##sfilter", ICON_AS_FILTER, v->type_mask != 0, TR("Filtro de tipo"))) igOpenPopup_Str("##sfilters", ImGuiPopupFlags_None);
    if (igBeginPopup("##sfilters", 0)) {
        filters_menu(v);
        igEndPopup();
    }
    igSameLine(0, 6 * sc);
    float right_w = (!o || !o->hide_header) ? igGetFrameHeight() + 6 * sc : 0;
    search_field(v, igGetContentRegionAvail().x - right_w);
    if (!o || !o->hide_header) {
        igSameLine(0, 6 * sc);
        if (ui_icon_button("##sstyle", ICON_AS_BROWSER, false, TR("Estilo Content Browser (Unreal)"))) v->style = ASSET_STYLE_CONTENT;
    }
    // Categories column
    int cats[ASSET_MAX_CATEGORIES];
    int nc = shelf_categories(o, cats, ASSET_MAX_CATEGORIES);
    ImVec2_c avail = igGetContentRegionAvail();
    float cw = fminf(170 * sc, avail.x * 0.35f);
    igBeginChild_Str("##cats", V2(cw, avail.y), ImGuiChildFlags_None, 0);
    ImDrawList* dl = igGetWindowDrawList();
    float fh = igGetFrameHeight(), isz = icon_size();
    for (int i = -2; i < nc; i++) {
        igPushID_Int(i + 10);
        const char* name = i == -2 ? TR("Favoritos") : (i == -1 ? TR("Todos") : TR(asset_category_get(cats[i])->name));
        IconId icon = i == -2 ? ICON_STAR : (i == -1 ? ICON_AS_GRID : (IconId)asset_category_get(cats[i])->icon);
        if (igSelectable_Bool("##cat", v->category == i, 0, V2(0, fh))) {
            v->category = i;
            sel_clear(v);
        }
        ImVec2_c mn = igGetItemRectMin();
        icon_draw(dl, icon, mn.x + 4 * sc, mn.y + (fh - isz) * 0.5f, isz, i == -2 ? COL32(240, 200, 60, 255) : g_theme.icon);
        ImDrawList_AddText_Vec2(dl, V2(mn.x + isz + 10 * sc, mn.y + (fh - igGetTextLineHeight()) * 0.5f), g_theme.text, name, NULL);
        igPopID();
    }
    igEndChild();
    igSameLine(0, 4 * sc);
    igBeginChild_Str("##shelfmain", V2(igGetContentRegionAvail().x, avail.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    float grid_h = igGetContentRegionAvail().y - igGetFrameHeight() - 4 * sc;
    draw_grid(app, db, v, igGetContentRegionAvail().x, fmaxf(grid_h, 20.0f));
    footer(app, db, v);
    igEndChild();
    (void)w;
    (void)h;
}

static void browser_body(App* app, View* v, float w, float h, const AssetBrowserOpts* o, ImVec2_c rect0) {
    AssetDB* db = app_assets(app);
    s_opts = o;
    atlas_pump();
    refresh(app, db, v, o);
    // Files dropped from Windows over this browser: imported into its folder
    ImGuiIO* io = igGetIO_Nil();
    const char** paths;
    if (io->MousePos.x >= rect0.x && io->MousePos.x < rect0.x + w && io->MousePos.y >= rect0.y && io->MousePos.y < rect0.y + h) {
        int n = app_assets_os_drop_take(app, &paths);
        if (n) import_paths(app, db, v, paths, n);
    }
    if (v->style == ASSET_STYLE_SHELF) shelf_style(app, db, v, w, h, o);
    else content_style(app, db, v, w, h, o);
    dialogs(app, db, v);
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByPopup) &&
                   io->MousePos.x >= rect0.x && io->MousePos.x < rect0.x + w && io->MousePos.y >= rect0.y && io->MousePos.y < rect0.y + h;
    if (hovered) keys(app, db, v);
    s_opts = NULL;
}

void asset_browser_draw(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Navegador de assets"), "asset_browser", x, y, w, h, wf)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    char key[32];
    snprintf(key, sizeof key, "area%d", ui_current_area());
    View* v = view_get(key, ASSET_STYLE_CONTENT);
    AssetBrowserOpts o = { v->style, NULL, 0, 0, NULL, NULL, false };
    ImVec2_c p = igGetWindowPos(), sz = igGetWindowSize();
    browser_body(app, v, sz.x, sz.y, &o, p);
    ui_area_end();
    igPopStyleVar(1);
}

void asset_browser_draw_ex(App* app, const char* id, float w, float h, const AssetBrowserOpts* o) {
    View* v = view_get(id, o ? o->style : ASSET_STYLE_SHELF);
    if (o) v->style = o->style;
    igPushID_Str(id);
    ImVec2_c p = igGetCursorScreenPos();
    igBeginChild_Str("##asset_component", V2(w, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    browser_body(app, v, w, h, o, p);
    igEndChild();
    igPopID();
}

// ---------------------------------------------------------------------------
// Drops outside the browser
// ---------------------------------------------------------------------------

bool asset_browser_drop_target(App* app, int* entry) { return accept_asset(app_assets(app), entry); }

int asset_browser_dragging(App* app) {
    (void)app;
    const ImGuiPayload* p = igGetDragDropPayload();
    return p && !strcmp(p->DataType, ASSET_DRAG_PAYLOAD) ? s_drag_entry : -1;
}

void asset_browser_open_drawer(App* app) {
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].editor == ED_ASSETS) { // open: close it (Ctrl+Space toggles in Unreal)
            app->floats[i].used = false;
            return;
        }
    ImGuiViewport* vp = igGetMainViewport();
    float r[4] = { vp->Pos.x + 8, vp->Pos.y + vp->Size.y * 0.58f, vp->Size.x - 16, vp->Size.y * 0.38f };
    app_float_open(app, ED_ASSETS, NULL, r);
}

void asset_browser_frame(App* app) {
    if (input_action(app, KM_ASSET_DRAWER)) asset_browser_open_drawer(app);
    const ImGuiPayload* p = igGetDragDropPayload();
    bool ours = p && !strcmp(p->DataType, ASSET_DRAG_PAYLOAD) && p->DataSize == (int)sizeof(AssetId);
    if (ours && igIsMouseReleased_Nil(ImGuiMouseButton_Left) && !s_drop_taken) {
        AssetId id;
        memcpy(&id, p->Data, sizeof id);
        AssetDB* db = app_assets(app);
        int e = asset_db_find(db, id);
        ImVec2_c m = igGetIO_Nil()->MousePos;
        bool over_window = igIsWindowHovered(ImGuiHoveredFlags_AnyWindow);
        if (e >= 0 && ((app->hover_editor == ED_VIEW3D && !over_window) || app->hover_editor == ED_SHADER))
            app_asset_drop(app, e, m.x, m.y);
    }
    if (!ours) s_drag_entry = -1;
    s_drop_taken = false;
}
