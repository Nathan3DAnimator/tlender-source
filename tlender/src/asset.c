#include "asset.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset_internal.h"
#include "docs.h"
#include "i18n.h"
#include "image.h"
#include "imageout.h"
#include "platform.h"
#include "platform_files.h"
#include "render.h"
#include "scene.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static bool grow(void** arr, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int c = *cap ? *cap : 16;
    while (c < need) c *= 2;
    void* n = realloc(*arr, (size_t)c * elem);
    if (!n) return false;
    *arr = n;
    *cap = c;
    return true;
}

static bool grow_u(void** arr, uint32_t* cap, uint32_t need, size_t elem) {
    if (need <= *cap) return true;
    uint32_t c = *cap ? *cap : 256;
    while (c < need) c *= 2;
    void* n = realloc(*arr, (size_t)c * elem);
    if (!n) return false;
    *arr = n;
    *cap = c;
    return true;
}

// ---------------------------------------------------------------------------
// Types and categories
// ---------------------------------------------------------------------------

static AssetType g_types[ASSET_MAX_TYPES];
static int g_type_count;
static AssetCategory g_cats[ASSET_MAX_CATEGORIES];
static int g_cat_count;

int asset_type_register(const AssetType* t) {
    int i = asset_type_find(t->id);
    if (i < 0) {
        if (g_type_count >= ASSET_MAX_TYPES) return -1;
        i = g_type_count++;
    }
    g_types[i] = *t;
    return i;
}
int asset_type_count(void) { return g_type_count; }
const AssetType* asset_type_get(int i) { return i >= 0 && i < g_type_count ? &g_types[i] : NULL; }
int asset_type_find(const char* id) {
    for (int i = 0; id && i < g_type_count; i++)
        if (!strcmp(g_types[i].id, id)) return i;
    return -1;
}

bool asset_type_has_thumb(const AssetType* t) {
    return t && (t->thumbnail || t->thumb_scene || (t->thumb_prepare && t->thumb_finish));
}

void asset_path_ext(const char* path, char* out, size_t cap) {
    const char* dot = NULL;
    for (const char* p = path; *p; p++) {
        if (*p == '.') dot = p;
        if (*p == '/' || *p == '\\') dot = NULL;
    }
    const char* e = dot ? dot + 1 : path; // a bare extension ("png") is its own extension
    if (!dot && strchr(path, '/')) e = "";
    size_t n = 0;
    for (; e[n] && n + 1 < cap; n++) out[n] = (char)tolower((unsigned char)e[n]);
    out[n] = '\0';
}

static bool ext_in_list(const char* ext, const char* list) {
    if (!list || !ext[0]) return false;
    size_t n = strlen(ext);
    for (const char* p = list; *p;) {
        const char* q = strchr(p, ';');
        size_t len = q ? (size_t)(q - p) : strlen(p);
        if (len == n && !strncmp(p, ext, n)) return true;
        if (!q) break;
        p = q + 1;
    }
    return false;
}

int asset_type_for_extension(const char* path_or_ext) {
    char ext[16];
    asset_path_ext(path_or_ext, ext, sizeof ext);
    for (int i = 0; i < g_type_count; i++)
        if (ext_in_list(ext, g_types[i].extensions)) return i;
    return -1;
}

int asset_category_register(const char* id, const char* name, int icon) {
    int i = asset_category_find(id);
    if (i < 0) {
        if (g_cat_count >= ASSET_MAX_CATEGORIES) return -1;
        i = g_cat_count++;
    }
    snprintf(g_cats[i].id, sizeof g_cats[i].id, "%s", id);
    g_cats[i].name = name;
    g_cats[i].icon = icon;
    return i;
}
int asset_category_count(void) { return g_cat_count; }
const AssetCategory* asset_category_get(int i) { return i >= 0 && i < g_cat_count ? &g_cats[i] : NULL; }
int asset_category_find(const char* id) {
    for (int i = 0; id && i < g_cat_count; i++)
        if (!strcmp(g_cats[i].id, id)) return i;
    return -1;
}

void asset_meta_add(AssetMetaList* m, const char* key, const char* fmt, ...) {
    if (m->count >= ASSET_META_MAX) return;
    snprintf(m->key[m->count], sizeof m->key[0], "%s", key);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->value[m->count], sizeof m->value[0], fmt, ap);
    va_end(ap);
    m->count++;
}

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------

void asset_fold_append(const char* s, char** out, uint32_t* len, uint32_t* cap) {
    size_t n = strlen(s);
    char tmp[512];
    char* buf = n < sizeof tmp ? tmp : malloc(n + 1);
    if (!buf) return;
    docs_fold(s, buf, n + 1);
    size_t fn = strlen(buf);
    if (grow_u((void**)out, cap, *len + (uint32_t)fn + 1, 1)) {
        memcpy(*out + *len, buf, fn + 1);
        *len += (uint32_t)fn;
    }
    if (buf != tmp) free(buf);
}

void asset_format_size(uint64_t b, char* out, size_t cap) {
    if (b >= (1ull << 30)) snprintf(out, cap, "%.1f GB", (double)b / (double)(1ull << 30));
    else if (b >= (1ull << 20)) snprintf(out, cap, "%.1f MB", (double)b / (double)(1ull << 20));
    else if (b >= 1024) snprintf(out, cap, "%.0f KB", (double)b / 1024.0);
    else snprintf(out, cap, "%u B", (unsigned)b);
}

const char* asset_path_leaf(const char* path) {
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

bool asset_parse_number(const char* s, double* out) {
    while (*s == ' ') s++;
    char* end;
    double v = strtod(s, &end);
    if (end == s) return false;
    while (*end == ' ') end++;
    char u[4] = { 0 };
    for (int i = 0; i < 3 && end[i]; i++) u[i] = (char)tolower((unsigned char)end[i]);
    if (u[0] == 'k') v *= 1024.0;
    else if (u[0] == 'm') v *= 1024.0 * 1024.0;
    else if (u[0] == 'g') v *= 1024.0 * 1024.0 * 1024.0;
    else if (u[0] && u[0] != 'b') return false;
    *out = v;
    return true;
}

const char* asset_hay_field(const char* hay, int field, size_t* len) {
    const char* p = hay;
    for (int f = 0; f < field && p; f++) {
        p = strchr(p, '\x01');
        if (p) p++;
    }
    if (!p) {
        *len = 0;
        return "";
    }
    const char* q = strchr(p, '\x01');
    *len = q ? (size_t)(q - p) : strlen(p);
    return p;
}

// ---------------------------------------------------------------------------
// Database strings
// ---------------------------------------------------------------------------

static uint32_t db_intern(AssetDB* db, const char* s) {
    if (!s || !s[0]) return 0;
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (!grow_u((void**)&db->str, &db->str_cap, db->str_len + n, 1)) return 0;
    uint32_t off = db->str_len;
    memcpy(db->str + off, s, n);
    db->str_len += n;
    return off;
}

static uint32_t lib_intern(AssetLibrary* l, const char* s) {
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (!grow_u((void**)&l->loose_str, &l->loose_str_cap, l->loose_str_len + n, 1)) return 0;
    uint32_t off = l->loose_str_len;
    memcpy(l->loose_str + off, s, n);
    l->loose_str_len += n;
    return off;
}

// ---------------------------------------------------------------------------
// Libraries
// ---------------------------------------------------------------------------

void asset_db_init(AssetDB* db, const char* cache_dir, const char* user_state_path) {
    memset(db, 0, sizeof *db);
    snprintf(db->cache_dir, sizeof db->cache_dir, "%s", cache_dir ? cache_dir : "");
    snprintf(db->user_state_path, sizeof db->user_state_path, "%s", user_state_path ? user_state_path : "");
    db->str = calloc(1, 256);
    db->str_cap = db->str ? 256 : 0;
    db->str_len = 1;
    db->index_dirty = true;
    asset_user_state_load(db);
}

static void lib_free(AssetLibrary* l) {
    asset_pack_close(l->pack);
    free(l->loose);
    free(l->loose_dirs);
    free(l->loose_str);
    memset(l, 0, sizeof *l);
}

void asset_db_free(AssetDB* db) {
    for (int i = 0; i < db->lib_count; i++) lib_free(&db->libs[i]);
    free(db->entries);
    free(db->str);
    free(db->folders);
    for (int s = 0; s < ASSET_SORT_COUNT; s++) free(db->sorted[s]);
    free(db->id_table);
    free(db->favorites);
    for (int i = 0; i < db->collection_count; i++) free(db->collections[i].ids);
    free(db->collections);
    asset_pack_close(db->thumb_cache);
    memset(db, 0, sizeof *db);
}

static void touch(AssetDB* db) {
    db->index_dirty = true;
    db->revision++;
}

static void pack_path(const AssetLibrary* l, char* out, size_t cap) { snprintf(out, cap, "%s/%s", l->path, ASSET_PACK_NAME); }

// A folder that doesn't exist yet counts as writable: it is made with the first asset written there (the project's
// "Assets" folder isn't created just by opening a file).
static bool folder_writable(const char* dir) {
    bool is_dir = false;
    if (!tl_file_stat(dir, NULL, NULL, &is_dir)) return true;
    if (!is_dir) return false;
    char t[1100];
    snprintf(t, sizeof t, "%s/.tlender_write_test", dir);
    FILE* f = tl_fopen(t, "wb");
    if (!f) return false;
    fclose(f);
    tl_remove_file(t);
    return true;
}

// The id of a loose file: from the library folder and the relative path (case-insensitive, as Windows paths are).
static AssetId loose_id(const AssetLibrary* l, const char* rel) {
    char buf[2200];
    size_t n = (size_t)snprintf(buf, sizeof buf, "%s|%s", l->path, rel);
    if (n >= sizeof buf) n = sizeof buf - 1;
    for (size_t i = 0; i < n; i++) buf[i] = buf[i] == '\\' ? '/' : (char)tolower((unsigned char)buf[i]);
    return asset_hash128(buf, n, 0x6c6f6f7365ull);
}

typedef struct ScanCtx {
    AssetDB* db;
    AssetLibrary* lib;
    char rel[1024];
    int depth;
} ScanCtx;

static void scan_dir(ScanCtx* c, const char* abs);

static void scan_one(void* user, const TlDirEntry* e) {
    ScanCtx* c = user;
    AssetLibrary* l = c->lib;
    if (e->name[0] == '.' || !strcmp(e->name, "__MACOSX")) return;
    char rel[1024];
    if (c->rel[0]) snprintf(rel, sizeof rel, "%s/%s", c->rel, e->name);
    else snprintf(rel, sizeof rel, "%s", e->name);
    if (e->is_dir) {
        if (c->depth >= 24 || !grow((void**)&l->loose_dirs, &l->loose_dir_cap, l->loose_dir_count + 1, sizeof *l->loose_dirs))
            return;
        l->loose_dirs[l->loose_dir_count++] = lib_intern(l, rel);
        ScanCtx sub = *c;
        snprintf(sub.rel, sizeof sub.rel, "%s", rel);
        sub.depth = c->depth + 1;
        char abs[1100];
        snprintf(abs, sizeof abs, "%s/%s", l->path, rel);
        scan_dir(&sub, abs);
        return;
    }
    if (!c->rel[0] && (!strcmp(e->name, ASSET_PACK_NAME) || !strcmp(e->name, ASSET_PACK_NAME ".tmp"))) return;
    if (asset_type_for_extension(e->name) < 0) return;
    if (l->loose_count >= 4000000 || !grow((void**)&l->loose, &l->loose_cap, l->loose_count + 1, sizeof *l->loose)) return;
    AssetLoose* f = &l->loose[l->loose_count++];
    f->path = lib_intern(l, rel);
    f->size = e->size;
    f->mtime = e->mtime;
    f->id = loose_id(l, rel);
}

static void scan_dir(ScanCtx* c, const char* abs) { tl_dir_walk(abs, scan_one, c); }

static void lib_scan(AssetDB* db, AssetLibrary* l) {
    l->loose_count = l->loose_dir_count = 0;
    l->loose_str_len = 0;
    lib_intern(l, ""); // offset 0 = ""
    if (!l->path[0]) return;
    ScanCtx c = { db, l, "", 0 };
    scan_dir(&c, l->path);
}

static void lib_open_pack(AssetLibrary* l) {
    char pp[1100], e[160] = "";
    pack_path(l, pp, sizeof pp);
    asset_pack_close(l->pack);
    l->pack = NULL;
    l->error[0] = '\0';
    if (!tl_file_stat(pp, NULL, NULL, NULL)) return; // made on the first write
    l->pack = asset_pack_open(pp, l->writable, e, sizeof e);
    if (!l->pack && l->writable) { // another Tlender writes it: read-only for this one
        l->pack = asset_pack_open(pp, false, e, sizeof e);
        if (l->pack) {
            l->writable = false;
            snprintf(l->error, sizeof l->error, "%s", TR("Em uso por outro Tlender: somente leitura"));
        }
    }
    if (!l->pack) snprintf(l->error, sizeof l->error, "%s", e);
}

int asset_db_add_library(AssetDB* db, const char* name, const char* path, int kind) {
    if (kind == ASSET_LIB_BUILTIN) {
        AssetPack* p = asset_builtin_pack_in(db->cache_dir);
        return p ? asset_db_add_pack_library(db, name, p, kind) : -1;
    }
    if (db->lib_count >= ASSET_MAX_LIBRARIES || !path || !path[0]) return -1;
    AssetLibrary* l = &db->libs[db->lib_count];
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name);
    snprintf(l->path, sizeof l->path, "%s", path);
    size_t n = strlen(l->path);
    while (n > 1 && (l->path[n - 1] == '/' || l->path[n - 1] == '\\')) l->path[--n] = '\0';
    for (char* p = l->path; *p; p++)
        if (*p == '\\') *p = '/';
    l->kind = kind;
    l->enabled = true;
    l->writable = folder_writable(l->path);
    lib_open_pack(l);
    lib_scan(db, l);
    db->lib_count++;
    touch(db);
    return db->lib_count - 1;
}

int asset_db_add_pack_library(AssetDB* db, const char* name, AssetPack* pack, int kind) {
    if (db->lib_count >= ASSET_MAX_LIBRARIES) {
        asset_pack_close(pack);
        return -1;
    }
    AssetLibrary* l = &db->libs[db->lib_count];
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name);
    l->kind = kind;
    l->enabled = true;
    l->pack = pack;
    l->writable = pack->writable && kind != ASSET_LIB_BUILTIN;
    lib_intern(l, "");
    db->lib_count++;
    touch(db);
    return db->lib_count - 1;
}

void asset_db_remove_library(AssetDB* db, int lib) {
    if (lib < 0 || lib >= db->lib_count) return;
    lib_free(&db->libs[lib]);
    memmove(&db->libs[lib], &db->libs[lib + 1], sizeof db->libs[0] * (size_t)(db->lib_count - lib - 1));
    db->lib_count--;
    memset(&db->libs[db->lib_count], 0, sizeof db->libs[0]);
    touch(db);
}

int asset_db_find_library(const AssetDB* db, int kind) {
    for (int i = 0; i < db->lib_count; i++)
        if (db->libs[i].kind == kind) return i;
    return -1;
}

bool asset_db_refresh(AssetDB* db, int lib) {
    if (lib < 0 || lib >= db->lib_count) return false;
    AssetLibrary* l = &db->libs[lib];
    if (!l->path[0]) return true;
    if (!l->pack || !l->pack->dirty) lib_open_pack(l); // a pack with changes of ours stays
    lib_scan(db, l);
    touch(db);
    return true;
}

bool asset_library_writable(const AssetDB* db, int lib) {
    return lib >= 0 && lib < db->lib_count && db->libs[lib].writable;
}

// The library's pack, created when missing and `create`.
static AssetPack* lib_pack(AssetDB* db, int lib, bool create, char* err, size_t err_cap) {
    AssetLibrary* l = &db->libs[lib];
    if (l->pack || !create) return l->pack;
    if (!l->writable || !l->path[0]) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return NULL;
    }
    char pp[1100];
    pack_path(l, pp, sizeof pp);
    tl_make_dirs(l->path);
    l->pack = asset_pack_open(pp, true, err, err_cap);
    return l->pack;
}

bool asset_db_flush(AssetDB* db, char* err, size_t err_cap) {
    bool ok = true;
    for (int i = 0; i < db->lib_count; i++) {
        AssetLibrary* l = &db->libs[i];
        if (l->pack && l->pack->dirty && l->writable && l->path[0] && !asset_pack_commit(l->pack, err, err_cap)) ok = false;
    }
    if (db->thumb_cache && db->thumb_cache->dirty && db->thumb_cache->writable) {
        char e[160];
        asset_pack_commit(db->thumb_cache, e, sizeof e);
    }
    if (db->user_state_dirty) asset_user_state_save(db);
    return ok;
}

// ---------------------------------------------------------------------------
// The index
// ---------------------------------------------------------------------------

typedef struct FolderMap {
    int* slot; // folder index + 1
    int cap;
} FolderMap;

static uint32_t str_hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static int folder_new(AssetDB* db, int lib, const char* path, int parent) {
    if (!grow((void**)&db->folders, &db->folder_cap, db->folder_count + 1, sizeof *db->folders)) return -1;
    AssetFolder* f = &db->folders[db->folder_count];
    memset(f, 0, sizeof *f);
    f->path = db_intern(db, path);
    f->name = path[0] ? db_intern(db, asset_path_leaf(path)) : db_intern(db, db->libs[lib].name);
    f->library = lib;
    f->parent = parent;
    f->first_child = f->next_sibling = -1;
    if (parent >= 0) {
        f->next_sibling = db->folders[parent].first_child;
        db->folders[parent].first_child = db->folder_count;
    }
    return db->folder_count++;
}

// The folder node of a path in the library (made with its parents when missing).
static int folder_ensure(AssetDB* db, FolderMap* m, int lib, int root, const char* path) {
    if (!path[0]) return root;
    if (db->folder_count * 2 + 2 > m->cap) { // rehash
        int cap = m->cap ? m->cap * 2 : 256;
        while (cap < db->folder_count * 2 + 2) cap *= 2;
        int* s = calloc((size_t)cap, sizeof *s);
        if (!s) return root;
        for (int i = 0; i < m->cap; i++)
            if (m->slot[i]) {
                uint32_t h = str_hash(asset_str(db, db->folders[m->slot[i] - 1].path)) & (uint32_t)(cap - 1);
                while (s[h]) h = (h + 1) & (uint32_t)(cap - 1);
                s[h] = m->slot[i];
            }
        free(m->slot);
        m->slot = s;
        m->cap = cap;
    }
    uint32_t h = str_hash(path) & (uint32_t)(m->cap - 1);
    for (; m->slot[h]; h = (h + 1) & (uint32_t)(m->cap - 1))
        if (!strcmp(asset_str(db, db->folders[m->slot[h] - 1].path), path)) return m->slot[h] - 1;
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", path);
    char* s = strrchr(parent, '/');
    if (s) *s = '\0';
    else parent[0] = '\0';
    int pi = folder_ensure(db, m, lib, root, parent);
    int fi = folder_new(db, lib, path, pi);
    if (fi < 0) return root;
    h = str_hash(path) & (uint32_t)(m->cap - 1); // the table may have grown in the recursion
    while (m->slot[h]) h = (h + 1) & (uint32_t)(m->cap - 1);
    m->slot[h] = fi + 1;
    return fi;
}

static const AssetDB* g_sort_db;
static int cmp_folder_name(const void* a, const void* b) {
    const AssetFolder* fa = &g_sort_db->folders[*(const int*)a];
    const AssetFolder* fb = &g_sort_db->folders[*(const int*)b];
    char x[256], y[256];
    docs_fold(asset_str(g_sort_db, fa->name), x, sizeof x);
    docs_fold(asset_str(g_sort_db, fb->name), y, sizeof y);
    return strcmp(x, y);
}

// Sorted children, pre-order numbers and counts.
static void folders_finish(AssetDB* db) {
    int n = db->folder_count;
    if (!n) return;
    int* kids = malloc(sizeof(int) * (size_t)n);
    int* stack = malloc(sizeof(int) * (size_t)(n + 1));
    int* order = malloc(sizeof(int) * (size_t)n);
    if (!kids || !stack || !order) {
        free(kids);
        free(stack);
        free(order);
        return;
    }
    g_sort_db = db;
    for (int i = 0; i < n; i++) {
        int k = 0;
        for (int c = db->folders[i].first_child; c >= 0; c = db->folders[c].next_sibling) kids[k++] = c;
        if (k > 1) {
            qsort(kids, (size_t)k, sizeof(int), cmp_folder_name);
            db->folders[i].first_child = kids[0];
            for (int j = 0; j < k; j++) db->folders[kids[j]].next_sibling = j + 1 < k ? kids[j + 1] : -1;
        }
    }
    int pre = 0, sp = 0;
    for (int r = 0; r < n; r++) { // the roots (one per library), in order
        if (db->folders[r].parent >= 0) continue;
        stack[sp++] = r;
        while (sp) {
            int f = stack[--sp];
            db->folders[f].pre = pre;
            order[pre++] = f;
            int k = 0;
            for (int c = db->folders[f].first_child; c >= 0; c = db->folders[c].next_sibling) kids[k++] = c;
            while (k) stack[sp++] = kids[--k]; // first child on top
        }
    }
    for (int i = pre - 1; i >= 0; i--) { // subtree ends and totals, children before parents
        AssetFolder* f = &db->folders[order[i]];
        f->end = f->pre + 1;
        f->total += f->count;
        for (int c = f->first_child; c >= 0; c = db->folders[c].next_sibling)
            if (db->folders[c].end > f->end) f->end = db->folders[c].end;
        if (f->parent >= 0) db->folders[f->parent].total += f->total;
    }
    free(kids);
    free(stack);
    free(order);
}

AssetPack* asset_entry_record(AssetDB* db, const AssetEntry* e, int* index) {
    *index = -1;
    if (!e || e->library < 0 || e->library >= db->lib_count) return NULL;
    AssetPack* p = db->libs[e->library].pack;
    if (!p || e->pack_asset < 0) return NULL;
    *index = e->pack_asset;
    return p;
}

static void hay_add(char** hay, uint32_t* len, uint32_t* cap, const char* s, bool sep) {
    if (s && s[0]) asset_fold_append(s, hay, len, cap);
    if (sep && grow_u((void**)hay, cap, *len + 2, 1)) {
        (*hay)[(*len)++] = '\x01';
        (*hay)[*len] = '\0';
    }
}

static void id_table_build(AssetDB* db) {
    uint32_t cap = 64;
    while (cap < (uint32_t)db->entry_count * 2 + 16) cap *= 2;
    uint32_t* t = calloc(cap, sizeof *t);
    if (!t) return;
    for (int i = 0; i < db->entry_count; i++) {
        uint32_t h = (uint32_t)(db->entries[i].id.lo ^ db->entries[i].id.hi) & (cap - 1);
        while (t[h]) h = (h + 1) & (cap - 1);
        t[h] = (uint32_t)i + 1;
    }
    free(db->id_table);
    db->id_table = t;
    db->id_table_cap = cap;
}

static bool fav_has(const AssetDB* db, AssetId id) {
    for (int i = 0; i < db->favorite_count; i++)
        if (asset_hash_eq(db->favorites[i], id)) return true;
    return false;
}

// The search text of entry i and its tags / author strings, from its record (name, catalog and extension given).
static void entry_text(AssetDB* db, int i, const char* name, const char* catalog, const char* ext, char** hay,
                       uint32_t* hay_len, uint32_t* hay_cap) {
    AssetEntry* e = &db->entries[i];
    int lib = e->library, pack_asset = e->pack_asset;
    // Haystack: name, tags, path (library + catalog), type, author, description, library, extension
    const AssetPack* p = db->libs[lib].pack;
    const PackAsset* pa = p && pack_asset >= 0 ? &p->assets[pack_asset] : NULL;
    const AssetType* t = asset_type_get(e->type);
    *hay_len = 0;
    if (*hay) (*hay)[0] = '\0';
    hay_add(hay, hay_len, hay_cap, name, true);
    hay_add(hay, hay_len, hay_cap, pa ? pack_str(p, pa->tags) : "", true);
    hay_add(hay, hay_len, hay_cap, catalog, true);
    if (t) {
        char tn[160];
        snprintf(tn, sizeof tn, "%s %s", t->id, TR(t->name));
        hay_add(hay, hay_len, hay_cap, tn, true);
    } else hay_add(hay, hay_len, hay_cap, "", true);
    hay_add(hay, hay_len, hay_cap, pa ? pack_str(p, pa->author) : "", true);
    hay_add(hay, hay_len, hay_cap, pa ? pack_str(p, pa->description) : "", true);
    hay_add(hay, hay_len, hay_cap, db->libs[lib].name, true);
    hay_add(hay, hay_len, hay_cap, ext, false);
    uint32_t tags = pa ? db_intern(db, pack_str(p, pa->tags)) : 0, author = pa ? db_intern(db, pack_str(p, pa->author)) : 0;
    uint32_t h = db_intern(db, *hay ? *hay : "");
    e = &db->entries[i];
    e->tags = tags;
    e->author = author;
    e->haystack = h;
}

static void entry_add(AssetDB* db, FolderMap* fm, int lib, int root, AssetId id, int type, int pack_asset, int loose,
                      const char* name, const char* catalog, const char* ext, uint64_t size, int64_t modified,
                      uint32_t flags, char** hay, uint32_t* hay_len, uint32_t* hay_cap) {
    if (!grow((void**)&db->entries, &db->entry_cap, db->entry_count + 1, sizeof *db->entries)) return;
    AssetEntry* e = &db->entries[db->entry_count];
    memset(e, 0, sizeof *e);
    e->id = id;
    e->library = (int16_t)lib;
    e->type = (int16_t)type;
    e->pack_asset = pack_asset;
    e->loose = loose;
    e->name = db_intern(db, name);
    e->catalog = db_intern(db, catalog);
    e->ext = db_intern(db, ext);
    e->size = size;
    e->modified = modified;
    e->flags = flags | (fav_has(db, id) ? ASSET_FAVORITE : 0);
    int folder = folder_ensure(db, fm, lib, root, catalog);
    e = &db->entries[db->entry_count]; // (the folder map doesn't move entries; kept for clarity)
    e->folder = folder;
    db->folders[folder].count++;
    entry_text(db, db->entry_count, name, catalog, ext, hay, hay_len, hay_cap);
    db->entry_count++;
}

void asset_db_index(AssetDB* db) {
    if (!db->index_dirty) return;
    db->index_dirty = false;
    db->entry_count = 0;
    db->folder_count = 0;
    db->str_len = 1;
    for (int s = 0; s < ASSET_SORT_COUNT; s++) {
        free(db->sorted[s]);
        db->sorted[s] = NULL;
    }
    char* hay = NULL;
    uint32_t hay_len = 0, hay_cap = 0;
    for (int li = 0; li < db->lib_count; li++) {
        AssetLibrary* l = &db->libs[li];
        if (!l->enabled) continue;
        FolderMap fm = { NULL, 0 };
        int root = folder_new(db, li, "", -1);
        if (root < 0) break;
        AssetPack* p = l->pack;
        if (p) {
            for (uint32_t f = 0; f < p->folder_count; f++) folder_ensure(db, &fm, li, root, pack_str(p, p->folders[f]));
            for (uint32_t i = 0; i < p->asset_count; i++) {
                const PackAsset* a = &p->assets[i];
                if (a->deleted || (a->flags & PACK_FLAG_SIDECAR)) continue;
                char ext[16] = "";
                if (a->file_count) asset_path_ext(pack_str(p, p->files[a->file_first].name), ext, sizeof ext);
                entry_add(db, &fm, li, root, a->id, asset_type_find(pack_str(p, a->type)), (int)i, -1, pack_str(p, a->name),
                          pack_str(p, a->catalog), ext, a->size, a->modified, 0, &hay, &hay_len, &hay_cap);
            }
        }
        for (int d = 0; d < l->loose_dir_count; d++) folder_ensure(db, &fm, li, root, l->loose_str + l->loose_dirs[d]);
        for (int i = 0; i < l->loose_count; i++) {
            const AssetLoose* f = &l->loose[i];
            const char* rel = l->loose_str + f->path;
            char name[256], cat[1024], ext[16];
            snprintf(cat, sizeof cat, "%s", rel);
            char* s = strrchr(cat, '/');
            const char* leaf = s ? s + 1 : cat;
            snprintf(name, sizeof name, "%s", leaf);
            char* dot = strrchr(name, '.');
            if (dot && dot != name) *dot = '\0';
            if (s) *s = '\0';
            else cat[0] = '\0';
            asset_path_ext(rel, ext, sizeof ext);
            int side = p ? asset_pack_find(p, f->id) : -1;
            if (side >= 0 && (p->assets[side].deleted || !(p->assets[side].flags & PACK_FLAG_SIDECAR))) side = -1;
            entry_add(db, &fm, li, root, f->id, asset_type_for_extension(ext), side, i, name, cat, ext, f->size, f->mtime,
                      ASSET_LOOSE, &hay, &hay_len, &hay_cap);
        }
        free(fm.slot);
    }
    free(hay);
    folders_finish(db);
    id_table_build(db);
    db->revision++;
}

int asset_db_find(AssetDB* db, AssetId id) {
    asset_db_index(db);
    for (int hop = 0; hop < 4; hop++) {
        if (db->id_table_cap) {
            uint32_t m = db->id_table_cap - 1, h = (uint32_t)(id.lo ^ id.hi) & m;
            for (uint32_t k; (k = db->id_table[h]) != 0; h = (h + 1) & m)
                if (asset_hash_eq(db->entries[k - 1].id, id)) return (int)k - 1;
        }
        bool moved = false; // a redirect in any library
        for (int i = 0; i < db->lib_count && !moved; i++)
            if (db->libs[i].pack) {
                AssetId to = asset_pack_resolve(db->libs[i].pack, id);
                if (!asset_hash_eq(to, id)) {
                    id = to;
                    moved = true;
                }
            }
        if (!moved) break;
    }
    return -1;
}

int asset_db_folder_find(AssetDB* db, int lib, const char* path) {
    asset_db_index(db);
    for (int i = 0; i < db->folder_count; i++)
        if (db->folders[i].library == lib && !strcmp(asset_str(db, db->folders[i].path), path ? path : "")) return i;
    return -1;
}

const AssetType* asset_entry_type(const AssetEntry* e) { return e ? asset_type_get(e->type) : NULL; }

const char* asset_entry_meta(AssetDB* db, const AssetEntry* e, const char* key) {
    int i;
    AssetPack* p = asset_entry_record(db, e, &i);
    return p ? asset_pack_meta(p, i, key) : NULL;
}

const char* asset_entry_description(AssetDB* db, const AssetEntry* e) {
    int i;
    AssetPack* p = asset_entry_record(db, e, &i);
    return p ? pack_str(p, p->assets[i].description) : "";
}

int asset_entry_dependencies(AssetDB* db, const AssetEntry* e, AssetId* out, int cap) {
    int i;
    AssetPack* p = asset_entry_record(db, e, &i);
    if (!p) return 0;
    const PackAsset* a = &p->assets[i];
    int n = 0;
    for (uint32_t k = 0; k < a->dep_count; k++)
        if (n < cap) out[n++] = p->deps[a->dep_first + k];
    return (int)a->dep_count;
}

int asset_entry_referencers(AssetDB* db, const AssetEntry* e, int* out, int cap) {
    int n = 0;
    for (int k = 0; k < db->entry_count; k++) {
        int i;
        AssetPack* p = asset_entry_record(db, &db->entries[k], &i);
        if (!p) continue;
        const PackAsset* a = &p->assets[i];
        for (uint32_t d = 0; d < a->dep_count; d++)
            if (asset_hash_eq(p->deps[a->dep_first + d], e->id)) {
                if (n < cap) out[n] = k;
                n++;
                break;
            }
    }
    return n;
}

void asset_entry_loose_path(const AssetDB* db, const AssetEntry* e, char* out, size_t cap) {
    out[0] = '\0';
    if (!(e->flags & ASSET_LOOSE) || e->library < 0 || e->library >= db->lib_count) return;
    const AssetLibrary* l = &db->libs[e->library];
    if (e->loose < 0 || e->loose >= l->loose_count) return;
    snprintf(out, cap, "%s/%s", l->path, l->loose_str + l->loose[e->loose].path);
}

// --- Sorting -----------------------------------------------------------------------------------------------------------

static int g_sort_key;
static int cmp_entry(const void* a, const void* b) {
    const AssetDB* db = g_sort_db;
    const AssetEntry* x = &db->entries[*(const int*)a];
    const AssetEntry* y = &db->entries[*(const int*)b];
    int r = 0;
    if (g_sort_key == ASSET_SORT_TYPE) {
        const AssetType* tx = asset_type_get(x->type);
        const AssetType* ty = asset_type_get(y->type);
        r = strcmp(tx ? tx->id : "~", ty ? ty->id : "~");
    } else if (g_sort_key == ASSET_SORT_DATE) {
        r = x->modified < y->modified ? -1 : x->modified > y->modified;
    } else if (g_sort_key == ASSET_SORT_SIZE) {
        r = x->size < y->size ? -1 : x->size > y->size;
    }
    if (!r) { // then by the folded name (the haystack starts with it)
        size_t nx, ny;
        const char* hx = asset_hay_field(asset_str(db, x->haystack), HAY_NAME, &nx);
        const char* hy = asset_hay_field(asset_str(db, y->haystack), HAY_NAME, &ny);
        r = strncmp(hx, hy, nx < ny ? nx : ny);
        if (!r) r = nx < ny ? -1 : nx > ny;
    }
    if (!r) r = x->library - y->library;
    if (!r) r = *(const int*)a - *(const int*)b;
    return r;
}

const int* asset_db_sorted(AssetDB* db, int sort) {
    asset_db_index(db);
    if (sort < 0 || sort >= ASSET_SORT_COUNT) sort = ASSET_SORT_NAME;
    if (!db->sorted[sort]) {
        int* s = malloc(sizeof(int) * (size_t)(db->entry_count ? db->entry_count : 1));
        if (!s) return NULL;
        for (int i = 0; i < db->entry_count; i++) s[i] = i;
        g_sort_db = db;
        g_sort_key = sort;
        qsort(s, (size_t)db->entry_count, sizeof(int), cmp_entry);
        db->sorted[sort] = s;
    }
    return db->sorted[sort];
}

// A packed entry changed only in its strings (rename, tags, author, description): its text made again and the entry
// moved to its new place in each sort order, without rebuilding the index (a library of 100 000 assets stays at a
// fraction of a millisecond per edit). Falls back to a rebuild when the index is stale anyway.
static void entry_patch(AssetDB* db, int i) {
    if (db->index_dirty || i < 0 || i >= db->entry_count) {
        touch(db);
        return;
    }
    AssetEntry* e = &db->entries[i];
    AssetPack* p = db->libs[e->library].pack;
    if ((e->flags & ASSET_LOOSE) || !p || e->pack_asset < 0) {
        if (!(e->flags & ASSET_LOOSE) || !p) {
            touch(db);
            return;
        }
    }
    char name[256], cat[1024], ext[16];
    snprintf(cat, sizeof cat, "%s", asset_str(db, e->catalog));
    snprintf(ext, sizeof ext, "%s", asset_str(db, e->ext));
    if (e->flags & ASSET_LOOSE) snprintf(name, sizeof name, "%s", asset_str(db, e->name));
    else {
        const PackAsset* a = &p->assets[e->pack_asset];
        snprintf(name, sizeof name, "%s", pack_str(p, a->name));
        e->modified = a->modified;
    }
    uint32_t no = db_intern(db, name);
    db->entries[i].name = no;
    char* hay = NULL;
    uint32_t hl = 0, hc = 0;
    entry_text(db, i, name, cat, ext, &hay, &hl, &hc);
    free(hay);
    // Each sort order: out of its old place, back in by binary search
    g_sort_db = db;
    for (int k = 0; k < ASSET_SORT_COUNT; k++) {
        int* o = db->sorted[k];
        if (!o) continue;
        int n = db->entry_count, at = -1;
        for (int j = 0; j < n; j++)
            if (o[j] == i) {
                at = j;
                break;
            }
        if (at < 0) {
            free(db->sorted[k]);
            db->sorted[k] = NULL;
            continue;
        }
        memmove(o + at, o + at + 1, sizeof(int) * (size_t)(n - at - 1));
        g_sort_key = k;
        int lo = 0, hi = n - 1; // over the n - 1 others
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (cmp_entry(&o[mid], &i) < 0) lo = mid + 1;
            else hi = mid;
        }
        memmove(o + lo + 1, o + lo, sizeof(int) * (size_t)(n - 1 - lo));
        o[lo] = i;
    }
    db->revision++;
}

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

AssetId asset_new_id(void) {
    static uint64_t counter;
    struct {
        double t;
        uint64_t c;
        void* addr;
        int r;
        int64_t now;
    } s = { tl_time_seconds(), ++counter, &counter, rand(), tl_unix_time() };
    return asset_hash128(&s, sizeof s, 0x617373657431ull);
}

static int entry_of_id(AssetDB* db, AssetId id) {
    db->index_dirty = true;
    return asset_db_find(db, id);
}

// The packed asset without rebuilding the index (imports add many). Returns its index in the pack, -1.
static int add_packed(AssetDB* db, int lib, const AssetNew* a, AssetId* out_id, char* err, size_t err_cap) {
    if (lib < 0 || lib >= db->lib_count) {
        set_err(err, err_cap, TR("Biblioteca inválida"));
        return -1;
    }
    AssetPack* p = lib_pack(db, lib, true, err, err_cap);
    if (!p) return -1;
    if (!db->libs[lib].writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return -1;
    }
    AssetId id = asset_new_id();
    int k = asset_pack_add_asset(p, id, a->type, a->name && a->name[0] ? a->name : TR("Asset"));
    if (k < 0) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return -1;
    }
    asset_pack_set_str(p, k, &p->assets[k].catalog, a->catalog);
    asset_pack_set_str(p, k, &p->assets[k].tags, a->tags);
    asset_pack_set_str(p, k, &p->assets[k].author, a->author);
    asset_pack_set_str(p, k, &p->assets[k].description, a->description);
    asset_pack_set_str(p, k, &p->assets[k].source, a->source);
    for (int i = 0; i < a->file_count; i++)
        if (!asset_pack_add_file(p, k, a->files[i].name, a->files[i].data, a->files[i].size, a->files[i].compress)) {
            asset_pack_delete(p, k);
            set_err(err, err_cap, TR("Erro ao gravar o pacote de assets"));
            return -1;
        }
    for (int i = 0; a->meta && i < a->meta->count; i++) asset_pack_set_meta(p, k, a->meta->key[i], a->meta->value[i]);
    if (a->dep_count) asset_pack_set_deps(p, k, a->deps, a->dep_count);
    if (a->catalog && a->catalog[0]) asset_pack_add_folder(p, a->catalog);
    if (out_id) *out_id = id;
    return k;
}

int asset_add(AssetDB* db, int lib, const AssetNew* a, AssetId* out_id, char* err, size_t err_cap) {
    AssetId id;
    if (add_packed(db, lib, a, &id, err, err_cap) < 0) return -1;
    touch(db);
    int e = entry_of_id(db, id);
    if (e >= 0 && a->thumb_rgba) asset_thumb_store(db, &db->entries[e], a->thumb_rgba);
    if (out_id) *out_id = id;
    return e;
}

static bool compressed_ext(const char* ext) {
    return ext_in_list(ext, "png;jpg;jpeg;webp;zip;gz;zst;mp4;mkv;avi;mov;usdz;jp2");
}

static uint8_t* read_whole(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    uint64_t size = 0;
    tl_file_stat(path, &size, NULL, NULL);
    uint8_t* d = malloc(size ? (size_t)size : 1);
    size_t got = d ? fread(d, 1, (size_t)size, f) : 0;
    fclose(f);
    if (!d || got != size) {
        free(d);
        return NULL;
    }
    *n = (size_t)size;
    return d;
}

static void base_name(const char* path, char* out, size_t cap) {
    const char* s = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') s = p + 1;
    snprintf(out, cap, "%s", s);
}

// One file as a packed asset (with its companions).
static bool import_file(AssetDB* db, int lib, const char* path, const char* catalog, char* err, size_t err_cap) {
    int ti = asset_type_for_extension(path);
    if (ti < 0) return false;
    const AssetType* t = asset_type_get(ti);
    size_t n = 0;
    uint8_t* data = read_whole(path, &n);
    if (!data) {
        set_err(err, err_cap, TR("Não foi possível ler o arquivo"));
        return false;
    }
    char file[260], name[260], ext[16];
    base_name(path, file, sizeof file);
    snprintf(name, sizeof name, "%s", file);
    char* dot = strrchr(name, '.');
    if (dot && dot != name) *dot = '\0';
    asset_path_ext(path, ext, sizeof ext);
    AssetFileIn files[33];
    uint8_t* bufs[33] = { data };
    files[0] = (AssetFileIn){ file, data, n, !compressed_ext(ext) };
    int nf = 1;
    char comp[32][ASSET_MAIN_FILE_LEN];
    int nc = t->companions ? t->companions(path, comp, 32) : 0;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char* sl = strrchr(dir, '/');
    char* bs = strrchr(dir, '\\');
    if (bs > sl) sl = bs;
    if (sl) *sl = '\0';
    else snprintf(dir, sizeof dir, ".");
    for (int i = 0; i < nc && i < 32; i++) {
        char cp[1400], cext[16];
        snprintf(cp, sizeof cp, "%s/%s", dir, comp[i]);
        size_t cn;
        uint8_t* cd = read_whole(cp, &cn);
        if (!cd) continue;
        asset_path_ext(comp[i], cext, sizeof cext);
        bufs[nf] = cd;
        files[nf] = (AssetFileIn){ comp[i], cd, cn, !compressed_ext(cext) };
        nf++;
    }
    AssetMetaList meta = { 0 };
    if (t->describe) t->describe(path, data, n, &meta);
    AssetNew a = { 0 };
    a.type = t->id;
    a.name = name;
    a.catalog = catalog;
    a.source = path;
    a.files = files;
    a.file_count = nf;
    a.meta = &meta;
    int e = add_packed(db, lib, &a, NULL, err, err_cap);
    for (int i = 0; i < nf; i++) free(bufs[i]);
    return e >= 0;
}

typedef struct ImportWalk {
    AssetDB* db;
    int lib;
    char dir[1024], catalog[1024];
    int count;
    char* err;
    size_t err_cap;
    int depth;
} ImportWalk;

static void import_walk_one(void* user, const TlDirEntry* e) {
    ImportWalk* w = user;
    if (e->name[0] == '.') return;
    char path[1100];
    snprintf(path, sizeof path, "%s/%s", w->dir, e->name);
    if (e->is_dir) {
        if (w->depth >= 24) return;
        ImportWalk sub = *w;
        snprintf(sub.dir, sizeof sub.dir, "%s", path);
        if (w->catalog[0]) snprintf(sub.catalog, sizeof sub.catalog, "%s/%s", w->catalog, e->name);
        else snprintf(sub.catalog, sizeof sub.catalog, "%s", e->name);
        sub.depth++;
        sub.count = 0;
        tl_dir_walk(path, import_walk_one, &sub);
        w->count += sub.count;
        return;
    }
    if (import_file(w->db, w->lib, path, w->catalog, w->err, w->err_cap)) w->count++;
}

int asset_import_paths(AssetDB* db, int lib, const char* const* paths, int count, const char* catalog, char* err,
                       size_t err_cap) {
    int added = 0;
    for (int i = 0; i < count; i++) {
        bool is_dir = false;
        if (!tl_file_stat(paths[i], NULL, NULL, &is_dir)) continue;
        if (is_dir) {
            ImportWalk w = { db, lib, "", "", 0, err, err_cap, 0 };
            snprintf(w.dir, sizeof w.dir, "%s", paths[i]);
            char leaf[260];
            base_name(paths[i], leaf, sizeof leaf);
            if (catalog && catalog[0]) snprintf(w.catalog, sizeof w.catalog, "%s/%s", catalog, leaf);
            else snprintf(w.catalog, sizeof w.catalog, "%s", leaf);
            AssetPack* p = lib_pack(db, lib, true, err, err_cap);
            if (p) asset_pack_add_folder(p, w.catalog);
            tl_dir_walk(paths[i], import_walk_one, &w);
            added += w.count;
        } else if (import_file(db, lib, paths[i], catalog ? catalog : "", err, err_cap)) {
            added++;
        }
    }
    if (added) touch(db);
    return added;
}

// The record holding an entry's editable data: the packed asset, or a loose file's sidecar (made when `create`).
static int entry_record(AssetDB* db, const AssetEntry* e, bool create, AssetPack** out, char* err, size_t err_cap) {
    *out = NULL;
    AssetLibrary* l = &db->libs[e->library];
    if (!l->writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return -1;
    }
    if (!(e->flags & ASSET_LOOSE)) {
        *out = l->pack;
        return e->pack_asset;
    }
    AssetPack* p = lib_pack(db, e->library, create, err, err_cap);
    if (!p) return -1;
    int k = asset_pack_find(p, e->id);
    if (k >= 0 && p->assets[k].deleted) k = -1;
    if (k < 0 && create) {
        k = asset_pack_add_asset(p, e->id, "@loose", asset_str(db, e->name));
        if (k >= 0) {
            p->assets[k].flags |= PACK_FLAG_SIDECAR;
            char rel[1100] = "";
            if (e->loose >= 0 && e->loose < l->loose_count) snprintf(rel, sizeof rel, "%s", l->loose_str + l->loose[e->loose].path);
            asset_pack_set_str(p, k, &p->assets[k].source, rel);
        }
    }
    *out = p;
    return k;
}

static bool valid_name(const char* name) {
    if (!name || !name[0]) return false;
    for (const char* c = name; *c; c++)
        if (strchr("/\\:*?\"<>|", *c)) return false;
    return true;
}

// Moves a loose file to a new relative path (the library's redirect follows it).
static bool loose_move(AssetDB* db, const AssetEntry* e, const char* new_rel, char* err, size_t err_cap) {
    AssetLibrary* l = &db->libs[e->library];
    char from[1100], to[1100];
    asset_entry_loose_path(db, e, from, sizeof from);
    snprintf(to, sizeof to, "%s/%s", l->path, new_rel);
    char dir[1100];
    snprintf(dir, sizeof dir, "%s", to);
    char* s = strrchr(dir, '/');
    if (s) {
        *s = '\0';
        tl_make_dirs(dir);
    }
    if (tl_file_stat(to, NULL, NULL, NULL)) {
        set_err(err, err_cap, TR("Já existe um arquivo com esse nome"));
        return false;
    }
    if (!tl_move_path(from, to)) {
        set_err(err, err_cap, TR("Não foi possível mover o arquivo"));
        return false;
    }
    AssetId nid = loose_id(l, new_rel);
    AssetPack* p = lib_pack(db, e->library, true, err, err_cap);
    if (p) {
        asset_pack_add_redirect(p, e->id, nid);
        int k = asset_pack_find(p, e->id); // the sidecar (tags, thumbnail) moves to the new id
        if (k >= 0 && !p->assets[k].deleted && (p->assets[k].flags & PACK_FLAG_SIDECAR) && asset_pack_change_id(p, k, nid))
            asset_pack_set_str(p, k, &p->assets[k].source, new_rel);
    }
    if (e->loose >= 0 && e->loose < l->loose_count) { // the loose list in place
        l->loose[e->loose].path = lib_intern(l, new_rel);
        l->loose[e->loose].id = nid;
    }
    touch(db);
    return true;
}

bool asset_rename(AssetDB* db, int entry, const char* name, char* err, size_t err_cap) {
    asset_db_index(db);
    if (entry < 0 || entry >= db->entry_count || !valid_name(name)) {
        set_err(err, err_cap, TR("Nome inválido"));
        return false;
    }
    AssetEntry e = db->entries[entry];
    if (!db->libs[e.library].writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    if (e.flags & ASSET_LOOSE) {
        char rel[1100];
        const char* cat = asset_str(db, e.catalog);
        const char* ext = asset_str(db, e.ext);
        if (cat[0]) snprintf(rel, sizeof rel, "%s/%s.%s", cat, name, ext);
        else snprintf(rel, sizeof rel, "%s.%s", name, ext);
        return loose_move(db, &e, rel, err, err_cap);
    }
    AssetPack* p = db->libs[e.library].pack;
    asset_pack_set_str(p, e.pack_asset, &p->assets[e.pack_asset].name, name);
    entry_patch(db, entry);
    return true;
}

bool asset_move(AssetDB* db, int entry, const char* catalog, char* err, size_t err_cap) {
    asset_db_index(db);
    if (entry < 0 || entry >= db->entry_count) return false;
    AssetEntry e = db->entries[entry];
    if (!db->libs[e.library].writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    if (!strcmp(asset_str(db, e.catalog), catalog ? catalog : "")) return true;
    if (e.flags & ASSET_LOOSE) {
        AssetLibrary* l = &db->libs[e.library];
        const char* rel = l->loose_str + l->loose[e.loose].path;
        char leaf[260], nrel[1100];
        snprintf(leaf, sizeof leaf, "%s", asset_path_leaf(rel));
        if (catalog && catalog[0]) snprintf(nrel, sizeof nrel, "%s/%s", catalog, leaf);
        else snprintf(nrel, sizeof nrel, "%s", leaf);
        return loose_move(db, &e, nrel, err, err_cap);
    }
    AssetPack* p = db->libs[e.library].pack;
    asset_pack_set_str(p, e.pack_asset, &p->assets[e.pack_asset].catalog, catalog);
    touch(db);
    return true;
}

bool asset_set_tags(AssetDB* db, int entry, const char* tags, char* err, size_t err_cap) {
    asset_db_index(db);
    if (entry < 0 || entry >= db->entry_count) return false;
    AssetPack* p;
    int k = entry_record(db, &db->entries[entry], true, &p, err, err_cap);
    if (k < 0) return false;
    bool had = db->entries[entry].pack_asset >= 0;
    asset_pack_set_str(p, k, &p->assets[k].tags, tags);
    if (had) entry_patch(db, entry);
    else touch(db); // a new sidecar: the entry points to it after the rebuild
    return true;
}

bool asset_set_info(AssetDB* db, int entry, const char* author, const char* description, char* err, size_t err_cap) {
    asset_db_index(db);
    if (entry < 0 || entry >= db->entry_count) return false;
    AssetPack* p;
    int k = entry_record(db, &db->entries[entry], true, &p, err, err_cap);
    if (k < 0) return false;
    bool had = db->entries[entry].pack_asset >= 0;
    if (author) asset_pack_set_str(p, k, &p->assets[k].author, author);
    if (description) asset_pack_set_str(p, k, &p->assets[k].description, description);
    if (had) entry_patch(db, entry);
    else touch(db);
    return true;
}

bool asset_delete(AssetDB* db, int entry, char* err, size_t err_cap) {
    asset_db_index(db);
    if (entry < 0 || entry >= db->entry_count) return false;
    AssetEntry e = db->entries[entry];
    AssetLibrary* l = &db->libs[e.library];
    if (!l->writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    if (e.flags & ASSET_LOOSE) {
        char path[1100];
        asset_entry_loose_path(db, &e, path, sizeof path);
        if (!tl_trash_path(path)) {
            set_err(err, err_cap, TR("Não foi possível apagar o arquivo"));
            return false;
        }
        if (l->pack && e.pack_asset >= 0) asset_pack_delete(l->pack, e.pack_asset);
        l->loose[e.loose] = l->loose[--l->loose_count]; // the list without it
    } else {
        asset_pack_delete(l->pack, e.pack_asset);
    }
    asset_set_favorite(db, e.id, false);
    for (int c = 0; c < db->collection_count; c++) asset_collection_set(db, c, e.id, false);
    touch(db);
    return true;
}

typedef struct IdSet {
    AssetId* ids;
    int count, cap;
} IdSet;

static bool idset_add(IdSet* s, AssetId id) {
    for (int i = 0; i < s->count; i++)
        if (asset_hash_eq(s->ids[i], id)) return false;
    if (!grow((void**)&s->ids, &s->cap, s->count + 1, sizeof *s->ids)) return false;
    s->ids[s->count++] = id;
    return true;
}

static void collect_deps(AssetDB* db, int entry, IdSet* s, int depth) {
    if (entry < 0 || depth > 32 || !idset_add(s, db->entries[entry].id)) return;
    AssetId deps[64];
    int n = asset_entry_dependencies(db, &db->entries[entry], deps, 64);
    for (int i = 0; i < n && i < 64; i++) collect_deps(db, asset_db_find(db, deps[i]), s, depth + 1);
}

int asset_migrate(AssetDB* db, const int* entries, int count, int dst, bool deps, char* err, size_t err_cap) {
    asset_db_index(db);
    if (dst < 0 || dst >= db->lib_count) return 0;
    AssetPack* p = lib_pack(db, dst, true, err, err_cap);
    if (!p || !db->libs[dst].writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return 0;
    }
    IdSet set = { 0 };
    for (int i = 0; i < count; i++) {
        if (entries[i] < 0 || entries[i] >= db->entry_count) continue;
        if (deps) collect_deps(db, entries[i], &set, 0);
        else idset_add(&set, db->entries[entries[i]].id);
    }
    int copied = 0;
    for (int i = 0; i < set.count; i++) {
        int k = asset_db_find(db, set.ids[i]);
        if (k < 0) continue;
        AssetEntry e = db->entries[k];
        if (e.library == dst) continue;
        int existing = asset_pack_find(p, e.id);
        if (existing >= 0 && !p->assets[existing].deleted) continue; // already there
        if (!(e.flags & ASSET_LOOSE)) {
            if (asset_pack_copy_asset(p, db->libs[e.library].pack, e.pack_asset) >= 0) copied++;
            continue;
        }
        // A loose file becomes a packed asset with the same id
        size_t n;
        uint8_t* d = asset_read_file(db, &e, 0, &n);
        if (!d) continue;
        char file[260];
        char path[1100];
        asset_entry_loose_path(db, &e, path, sizeof path);
        base_name(path, file, sizeof file);
        int a = asset_pack_add_asset(p, e.id, e.type >= 0 ? asset_type_get(e.type)->id : "", asset_str(db, e.name));
        if (a >= 0 && asset_pack_add_file(p, a, file, d, n, !compressed_ext(asset_str(db, e.ext)))) {
            asset_pack_set_str(p, a, &p->assets[a].catalog, asset_str(db, e.catalog));
            asset_pack_set_str(p, a, &p->assets[a].source, path);
            copied++;
        }
        free(d);
    }
    free(set.ids);
    if (copied) touch(db);
    return copied;
}

static bool catalog_under(const char* cat, const char* path) {
    size_t n = strlen(path);
    return !strncmp(cat, path, n) && (cat[n] == '\0' || cat[n] == '/');
}

bool asset_folder_add(AssetDB* db, int lib, const char* path, char* err, size_t err_cap) {
    if (lib < 0 || lib >= db->lib_count || !path || !path[0]) return false;
    AssetLibrary* l = &db->libs[lib];
    if (!l->writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    AssetPack* p = lib_pack(db, lib, true, err, err_cap);
    if (!p || !asset_pack_add_folder(p, path)) return false;
    touch(db);
    return true;
}

bool asset_folder_rename(AssetDB* db, int lib, const char* path, const char* new_path, char* err, size_t err_cap) {
    asset_db_index(db);
    if (lib < 0 || lib >= db->lib_count || !path[0] || !new_path[0]) return false;
    AssetLibrary* l = &db->libs[lib];
    if (!l->writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    size_t n = strlen(path);
    AssetPack* p = l->pack;
    if (p) {
        for (uint32_t i = 0; i < p->asset_count; i++) {
            PackAsset* a = &p->assets[i];
            const char* cat = pack_str(p, a->catalog);
            if (a->deleted || (a->flags & PACK_FLAG_SIDECAR) || !catalog_under(cat, path)) continue;
            char nc[1100];
            snprintf(nc, sizeof nc, "%s%s", new_path, cat + n);
            asset_pack_set_str(p, (int)i, &a->catalog, nc);
        }
        for (uint32_t i = 0; i < p->folder_count; i++) {
            const char* f = pack_str(p, p->folders[i]);
            if (!catalog_under(f, path)) continue;
            char nf[1100];
            snprintf(nf, sizeof nf, "%s%s", new_path, f + n);
            p->folders[i] = asset_pack_intern(p, nf);
            p->dirty = true;
        }
    }
    // Loose files: the folder moves on disk (each file leaves a redirect)
    bool has_disk = false;
    for (int i = 0; i < l->loose_dir_count; i++)
        if (!strcmp(l->loose_str + l->loose_dirs[i], path)) has_disk = true;
    if (has_disk && l->path[0]) {
        char from[1100], to[1100];
        snprintf(from, sizeof from, "%s/%s", l->path, path);
        snprintf(to, sizeof to, "%s/%s", l->path, new_path);
        if (!tl_move_path(from, to)) {
            set_err(err, err_cap, TR("Não foi possível mover a pasta"));
            touch(db);
            return false;
        }
        AssetPack* rp = lib_pack(db, lib, true, err, err_cap);
        for (int i = 0; i < l->loose_count && rp; i++) {
            const char* rel = l->loose_str + l->loose[i].path;
            if (!catalog_under(rel, path)) continue;
            char nrel[1100];
            snprintf(nrel, sizeof nrel, "%s%s", new_path, rel + n);
            asset_pack_add_redirect(rp, l->loose[i].id, loose_id(l, nrel));
        }
        lib_scan(db, l);
    }
    touch(db);
    return true;
}

bool asset_folder_delete(AssetDB* db, int lib, const char* path, char* err, size_t err_cap) {
    asset_db_index(db);
    if (lib < 0 || lib >= db->lib_count || !path[0]) return false;
    AssetLibrary* l = &db->libs[lib];
    if (!l->writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    AssetPack* p = l->pack;
    if (p) {
        for (uint32_t i = 0; i < p->asset_count; i++) {
            PackAsset* a = &p->assets[i];
            if (!a->deleted && !(a->flags & PACK_FLAG_SIDECAR) && catalog_under(pack_str(p, a->catalog), path))
                asset_pack_delete(p, (int)i);
        }
        for (uint32_t i = 0; i < p->folder_count;)
            if (catalog_under(pack_str(p, p->folders[i]), path)) {
                p->folders[i] = p->folders[--p->folder_count];
                p->dirty = true;
            } else i++;
    }
    for (int i = 0; i < l->loose_dir_count; i++)
        if (!strcmp(l->loose_str + l->loose_dirs[i], path) && l->path[0]) {
            char abs[1100];
            snprintf(abs, sizeof abs, "%s/%s", l->path, path);
            tl_trash_path(abs);
            lib_scan(db, l);
            break;
        }
    touch(db);
    return true;
}

bool asset_library_compact(AssetDB* db, int lib, uint64_t* saved, char* err, size_t err_cap) {
    if (saved) *saved = 0;
    if (lib < 0 || lib >= db->lib_count) return false;
    AssetLibrary* l = &db->libs[lib];
    if (!l->pack) return true;
    if (!l->writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    bool ok = asset_pack_compact(l->pack, saved, err, err_cap);
    touch(db);
    return ok;
}

// ---------------------------------------------------------------------------
// Favorites, collections, the user state file
// ---------------------------------------------------------------------------

bool asset_is_favorite(const AssetDB* db, AssetId id) { return fav_has(db, id); }

static void entry_flag_refresh(AssetDB* db, AssetId id) {
    if (!db->id_table_cap || db->index_dirty) return;
    uint32_t m = db->id_table_cap - 1, h = (uint32_t)(id.lo ^ id.hi) & m;
    for (uint32_t k; (k = db->id_table[h]) != 0; h = (h + 1) & m)
        if (asset_hash_eq(db->entries[k - 1].id, id)) {
            AssetEntry* e = &db->entries[k - 1];
            e->flags = (e->flags & ~(uint32_t)ASSET_FAVORITE) | (fav_has(db, id) ? ASSET_FAVORITE : 0);
        }
}

void asset_set_favorite(AssetDB* db, AssetId id, bool on) {
    for (int i = 0; i < db->favorite_count; i++)
        if (asset_hash_eq(db->favorites[i], id)) {
            if (!on) {
                db->favorites[i] = db->favorites[--db->favorite_count];
                db->user_state_dirty = true;
                entry_flag_refresh(db, id);
                db->revision++;
            }
            return;
        }
    if (!on || !grow((void**)&db->favorites, &db->favorite_cap, db->favorite_count + 1, sizeof *db->favorites)) return;
    db->favorites[db->favorite_count++] = id;
    db->user_state_dirty = true;
    entry_flag_refresh(db, id);
    db->revision++;
}

int asset_collection_add(AssetDB* db, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < db->collection_count; i++)
        if (!strcmp(db->collections[i].name, name)) return i;
    if (!grow((void**)&db->collections, &db->collection_cap, db->collection_count + 1, sizeof *db->collections)) return -1;
    AssetCollection* c = &db->collections[db->collection_count];
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", name);
    static const uint32_t colors[6] = { 0xFF4A9EE8u, 0xFF5BC27Bu, 0xFFE0A040u, 0xFFD068C8u, 0xFF60C0E0u, 0xFF7070E8u };
    c->color = colors[db->collection_count % 6];
    db->user_state_dirty = true;
    db->revision++;
    return db->collection_count++;
}

void asset_collection_remove(AssetDB* db, int c) {
    if (c < 0 || c >= db->collection_count) return;
    free(db->collections[c].ids);
    memmove(&db->collections[c], &db->collections[c + 1], sizeof *db->collections * (size_t)(db->collection_count - c - 1));
    db->collection_count--;
    db->user_state_dirty = true;
    db->revision++;
}

bool asset_collection_rename(AssetDB* db, int c, const char* name) {
    if (c < 0 || c >= db->collection_count || !name || !name[0]) return false;
    for (int i = 0; i < db->collection_count; i++)
        if (i != c && !strcmp(db->collections[i].name, name)) return false;
    snprintf(db->collections[c].name, sizeof db->collections[c].name, "%s", name);
    db->user_state_dirty = true;
    db->revision++;
    return true;
}

bool asset_collection_has(const AssetDB* db, int c, AssetId id) {
    if (c < 0 || c >= db->collection_count) return false;
    for (int i = 0; i < db->collections[c].count; i++)
        if (asset_hash_eq(db->collections[c].ids[i], id)) return true;
    return false;
}

void asset_collection_set(AssetDB* db, int c, AssetId id, bool in) {
    if (c < 0 || c >= db->collection_count) return;
    AssetCollection* col = &db->collections[c];
    for (int i = 0; i < col->count; i++)
        if (asset_hash_eq(col->ids[i], id)) {
            if (!in) {
                col->ids[i] = col->ids[--col->count];
                db->user_state_dirty = true;
                db->revision++;
            }
            return;
        }
    if (!in || !grow((void**)&col->ids, &col->cap, col->count + 1, sizeof *col->ids)) return;
    col->ids[col->count++] = id;
    db->user_state_dirty = true;
    db->revision++;
}

bool asset_user_state_save(AssetDB* db) {
    if (!db->user_state_path[0]) return false;
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", db->user_state_path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    fprintf(f, "TLASSETS 1\n");
    char hex[33];
    for (int i = 0; i < db->favorite_count; i++) {
        asset_hash_hex(db->favorites[i], hex);
        fprintf(f, "fav %s\n", hex);
    }
    for (int c = 0; c < db->collection_count; c++) {
        fprintf(f, "col %08x %s\n", db->collections[c].color, db->collections[c].name);
        for (int i = 0; i < db->collections[c].count; i++) {
            asset_hash_hex(db->collections[c].ids[i], hex);
            fprintf(f, "ci %s\n", hex);
        }
    }
    bool ok = fclose(f) == 0 && tl_replace_file(tmp, db->user_state_path);
    if (ok) db->user_state_dirty = false;
    return ok;
}

bool asset_user_state_load(AssetDB* db) {
    if (!db->user_state_path[0]) return false;
    FILE* f = tl_fopen(db->user_state_path, "rb");
    if (!f) return false;
    char line[512];
    int col = -1;
    if (!fgets(line, sizeof line, f) || strncmp(line, "TLASSETS ", 9)) {
        fclose(f);
        return false;
    }
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        AssetId id;
        if (!strncmp(line, "fav ", 4) && asset_hash_from_hex(line + 4, &id)) {
            if (grow((void**)&db->favorites, &db->favorite_cap, db->favorite_count + 1, sizeof *db->favorites))
                db->favorites[db->favorite_count++] = id;
        } else if (!strncmp(line, "col ", 4) && n > 13) {
            unsigned color = 0;
            sscanf(line + 4, "%8x", &color);
            col = asset_collection_add(db, line + 13);
            if (col >= 0) db->collections[col].color = color;
        } else if (!strncmp(line, "ci ", 3) && col >= 0 && asset_hash_from_hex(line + 3, &id)) {
            asset_collection_set(db, col, id, true);
        }
    }
    fclose(f);
    db->user_state_dirty = false;
    return true;
}

// ---------------------------------------------------------------------------
// Reading, extracting, applying
// ---------------------------------------------------------------------------

int asset_file_count(AssetDB* db, const AssetEntry* e) {
    if (e->flags & ASSET_LOOSE) return 1;
    AssetPack* p = db->libs[e->library].pack;
    return p && e->pack_asset >= 0 ? (int)p->assets[e->pack_asset].file_count : 0;
}

const char* asset_file_name(AssetDB* db, const AssetEntry* e, int file) {
    if (e->flags & ASSET_LOOSE) {
        const AssetLibrary* l = &db->libs[e->library];
        return e->loose >= 0 ? asset_path_leaf(l->loose_str + l->loose[e->loose].path) : "";
    }
    AssetPack* p = db->libs[e->library].pack;
    if (!p || e->pack_asset < 0 || file < 0 || (uint32_t)file >= p->assets[e->pack_asset].file_count) return "";
    return pack_str(p, p->files[p->assets[e->pack_asset].file_first + (uint32_t)file].name);
}

uint8_t* asset_read_file(AssetDB* db, const AssetEntry* e, int file, size_t* n) {
    if (e->flags & ASSET_LOOSE) {
        char path[1100];
        asset_entry_loose_path(db, e, path, sizeof path);
        return file == 0 ? read_whole(path, n) : NULL;
    }
    AssetPack* p = db->libs[e->library].pack;
    return p ? asset_pack_read_file(p, e->pack_asset, (uint32_t)file, n) : NULL;
}

// The content stamp of an entry: its files' hashes (packed), or size and date (loose).
static AssetHash entry_stamp(AssetDB* db, const AssetEntry* e) {
    if (e->flags & ASSET_LOOSE) {
        const AssetLibrary* l = &db->libs[e->library];
        struct {
            AssetId id;
            uint64_t size;
            int64_t mtime;
        } s = { e->id, 0, 0 };
        if (e->loose >= 0 && e->loose < l->loose_count) {
            s.size = l->loose[e->loose].size;
            s.mtime = l->loose[e->loose].mtime;
        }
        return asset_hash128(&s, sizeof s, 1);
    }
    const AssetPack* p = db->libs[e->library].pack;
    const PackAsset* a = &p->assets[e->pack_asset];
    AssetHash h = asset_hash128(&e->id, sizeof e->id, 2);
    for (uint32_t i = 0; i < a->file_count; i++) {
        const PackFile* f = &p->files[a->file_first + i];
        AssetHash parts[2] = { h, f->hash };
        h = asset_hash128(parts, sizeof parts, 3);
    }
    return h;
}

static bool write_file(const char* path, const void* d, size_t n) {
    char dir[1100];
    snprintf(dir, sizeof dir, "%s", path);
    char* s = strrchr(dir, '/');
    if (s) {
        *s = '\0';
        tl_make_dirs(dir);
    }
    char tmp[1110];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    return ok && tl_replace_file(tmp, path);
}

bool asset_extract(AssetDB* db, const AssetEntry* e, char* dir, size_t dir_cap, char* main_file, size_t main_cap, char* err,
                   size_t err_cap) {
    if (e->flags & ASSET_LOOSE) {
        char path[1100];
        asset_entry_loose_path(db, e, path, sizeof path);
        snprintf(main_file, main_cap, "%s", path);
        char* s = strrchr(path, '/');
        if (s) *s = '\0';
        snprintf(dir, dir_cap, "%s", path);
        return true;
    }
    AssetPack* p = db->libs[e->library].pack;
    if (!p || e->pack_asset < 0) {
        set_err(err, err_cap, TR("Asset não encontrado"));
        return false;
    }
    if (!db->cache_dir[0]) {
        set_err(err, err_cap, TR("Sem pasta de cache para os assets"));
        return false;
    }
    char hex[33];
    asset_hash_hex(entry_stamp(db, e), hex);
    snprintf(dir, dir_cap, "%s/files/%s", db->cache_dir, hex);
    const PackAsset* a = &p->assets[e->pack_asset];
    snprintf(main_file, main_cap, "%s/%s", dir, a->file_count ? pack_str(p, p->files[a->file_first].name) : "");
    char marker[1100];
    snprintf(marker, sizeof marker, "%s/.complete", dir);
    if (tl_file_stat(marker, NULL, NULL, NULL)) return true; // extracted before (same content)
    if (!tl_make_dirs(dir)) {
        set_err(err, err_cap, TR("Não foi possível criar a pasta de cache"));
        return false;
    }
    for (uint32_t i = 0; i < a->file_count; i++) {
        const char* name = pack_str(p, p->files[a->file_first + i].name);
        if (strstr(name, "..") || name[0] == '/' || strchr(name, ':')) continue; // stays inside the folder
        size_t n;
        uint8_t* d = asset_pack_read_file(p, e->pack_asset, i, &n);
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", dir, name);
        bool ok = d && write_file(path, d, n);
        free(d);
        if (!ok) {
            set_err(err, err_cap, TR("Erro ao extrair os arquivos do asset"));
            return false;
        }
        a = &p->assets[e->pack_asset];
    }
    write_file(marker, "ok", 2);
    return true;
}

bool asset_apply(AssetDB* db, int entry, AssetApplyCtx* ctx, AssetApplyResult* r, char* err, size_t err_cap) {
    asset_db_index(db);
    memset(r, 0, sizeof *r);
    r->material = r->image = r->action = -1;
    if (entry < 0 || entry >= db->entry_count) {
        set_err(err, err_cap, TR("Asset não encontrado"));
        return false;
    }
    AssetEntry e = db->entries[entry];
    const AssetType* t = asset_type_get(e.type);
    if (!t || !t->apply) {
        set_err(err, err_cap, TR("Este tipo de asset não pode ser aplicado aqui"));
        return false;
    }
    char dir[1100], main_file[1400];
    if (!asset_extract(db, &e, dir, sizeof dir, main_file, sizeof main_file, err, err_cap)) return false;
    ctx->dir = dir;
    ctx->main_file = main_file;
    ctx->entry = &db->entries[entry];
    ctx->db = db;
    r->undo_label = t->name;
    bool ok = t->apply(ctx, r, err, err_cap);
    ctx->dir = ctx->main_file = NULL;
    ctx->entry = NULL;
    return ok;
}

bool asset_apply_file(AssetDB* db, const char* path, AssetApplyCtx* ctx, AssetApplyResult* r, char* err, size_t err_cap) {
    memset(r, 0, sizeof *r);
    r->material = r->image = r->action = -1;
    const AssetType* t = asset_type_get(asset_type_for_extension(path));
    if (!t || !t->apply) {
        set_err(err, err_cap, TR("Nenhum tipo de asset abre este arquivo"));
        return false;
    }
    char dir[1100];
    snprintf(dir, sizeof dir, "%s", path);
    for (char* p = dir; *p; p++)
        if (*p == '\\') *p = '/';
    char* s = strrchr(dir, '/');
    if (s) *s = '\0';
    else snprintf(dir, sizeof dir, ".");
    ctx->dir = dir;
    ctx->main_file = path;
    ctx->entry = NULL;
    ctx->db = db;
    r->undo_label = t->name;
    bool ok = t->apply(ctx, r, err, err_cap);
    ctx->dir = ctx->main_file = NULL;
    return ok;
}

// ---------------------------------------------------------------------------
// Thumbnails
// ---------------------------------------------------------------------------

static AssetPack* thumb_cache(AssetDB* db, bool create) {
    if (db->thumb_cache || !db->cache_dir[0]) return db->thumb_cache;
    char path[1100], e[160];
    snprintf(path, sizeof path, "%s/thumbs" ASSET_PACK_EXT, db->cache_dir);
    if (!create && !tl_file_stat(path, NULL, NULL, NULL)) return NULL;
    tl_make_dirs(db->cache_dir);
    db->thumb_cache = asset_pack_open(path, true, e, sizeof e);
    if (!db->thumb_cache) db->thumb_cache = asset_pack_open(path, false, e, sizeof e); // another Tlender has it
    return db->thumb_cache;
}

static AssetId cache_key(AssetDB* db, const AssetEntry* e) {
    AssetHash parts[2] = { e->id, entry_stamp(db, e) };
    return asset_hash128(parts, sizeof parts, 4);
}

// Where an entry's thumbnail lives: the pack record holding it.
static AssetPack* thumb_home(AssetDB* db, const AssetEntry* e, int* index, bool* stamped) {
    *stamped = false;
    int i;
    AssetPack* p = asset_entry_record(db, e, &i);
    if (p && !(e->flags & ASSET_LOOSE)) {
        *index = i;
        return p;
    }
    if (p && (e->flags & ASSET_LOOSE)) { // a loose file's sidecar, valid while the file hasn't changed
        *index = i;
        *stamped = true;
        return p;
    }
    return NULL;
}

uint8_t* asset_thumb_png(AssetDB* db, const AssetEntry* e, size_t* n) {
    int i;
    bool stamped;
    AssetPack* p = thumb_home(db, e, &i, &stamped);
    if (p && p->assets[i].thumb >= 0) {
        char hex[33];
        bool fresh = true;
        if (stamped) {
            asset_hash_hex(entry_stamp(db, e), hex);
            const char* s = asset_pack_meta(p, i, "stamp");
            fresh = s && !strcmp(s, hex);
        }
        if (fresh) return asset_pack_read_block(p, (uint32_t)p->assets[i].thumb, n);
    }
    AssetPack* c = thumb_cache(db, false);
    if (!c) return NULL;
    int k = asset_pack_find(c, cache_key(db, e));
    if (k < 0 || c->assets[k].deleted || c->assets[k].thumb < 0) return NULL;
    return asset_pack_read_block(c, (uint32_t)c->assets[k].thumb, n);
}

bool asset_has_thumb(AssetDB* db, const AssetEntry* e) {
    int i;
    bool stamped;
    AssetPack* p = thumb_home(db, e, &i, &stamped);
    if (p && p->assets[i].thumb >= 0 && !stamped) return true;
    size_t n;
    uint8_t* d = asset_thumb_png(db, e, &n);
    free(d);
    return d != NULL;
}

bool asset_thumb_store(AssetDB* db, const AssetEntry* e, const uint8_t* rgba) {
    size_t n = 0;
    uint8_t* png = png_encode(rgba, ASSET_THUMB_SIZE, ASSET_THUMB_SIZE, 4, 8, 90, &n);
    if (!png) return false;
    bool ok = false;
    AssetLibrary* l = &db->libs[e->library];
    if (l->writable && (l->pack || (e->flags & ASSET_LOOSE))) {
        AssetPack* p;
        char err[64];
        int k = entry_record(db, e, true, &p, err, sizeof err);
        if (k >= 0) {
            ok = asset_pack_set_thumb(p, k, png, n);
            if (ok && (e->flags & ASSET_LOOSE)) {
                char hex[33];
                asset_hash_hex(entry_stamp(db, e), hex);
                asset_pack_set_meta(p, k, "stamp", hex);
            }
        }
        if (ok && (e->flags & ASSET_LOOSE) && e->pack_asset < 0 && !db->index_dirty) { // a new sidecar: the entry points to it
            int ei = asset_db_find(db, e->id);
            if (ei >= 0) db->entries[ei].pack_asset = k;
        }
    }
    if (!ok) {
        AssetPack* c = thumb_cache(db, true);
        if (c && c->writable) {
            AssetId key = cache_key(db, e);
            int k = asset_pack_find(c, key);
            if (k < 0 || c->assets[k].deleted) k = asset_pack_add_asset(c, key, "thumb", "");
            ok = k >= 0 && asset_pack_set_thumb(c, k, png, n);
        }
    }
    free(png);
    db->revision++;
    return ok;
}

void asset_thumb_fit(const uint8_t* src, int w, int h, uint8_t* rgba, int size) {
    memset(rgba, 0, (size_t)size * size * 4);
    if (!src || w <= 0 || h <= 0) return;
    float s = (float)size / (float)(w > h ? w : h);
    int ow = (int)lroundf((float)w * s), oh = (int)lroundf((float)h * s);
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    int ox = (size - ow) / 2, oy = (size - oh) / 2;
    for (int y = 0; y < oh; y++) {
        int y0 = (int)((float)y / s), y1 = (int)((float)(y + 1) / s);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > h) y1 = h;
        for (int x = 0; x < ow; x++) {
            int x0 = (int)((float)x / s), x1 = (int)((float)(x + 1) / s);
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > w) x1 = w;
            // Box average weighted by alpha (no dark fringes around transparent pixels)
            uint64_t acc[4] = { 0, 0, 0, 0 }, cnt = 0;
            int step = (x1 - x0) * (y1 - y0) > 4096 ? 4 : 1; // big reductions sample a grid
            for (int yy = y0; yy < y1; yy += step)
                for (int xx = x0; xx < x1; xx += step) {
                    const uint8_t* p = src + ((size_t)yy * w + xx) * 4;
                    acc[0] += (uint64_t)p[0] * p[3];
                    acc[1] += (uint64_t)p[1] * p[3];
                    acc[2] += (uint64_t)p[2] * p[3];
                    acc[3] += p[3];
                    cnt++;
                }
            uint8_t* o = rgba + ((size_t)(oy + y) * size + ox + x) * 4;
            if (acc[3]) {
                for (int k = 0; k < 3; k++) o[k] = (uint8_t)(acc[k] / acc[3]);
            }
            o[3] = (uint8_t)(acc[3] / (cnt ? cnt : 1));
        }
    }
}

// --- Rendering a preview scene -------------------------------------------------------------------------------------------

struct AssetThumbJob {
    AssetId id;
    int mode; // 0 worker thread, 1 render, 2 done, -1 failed
    TlThread* thread;
    volatile int32_t state; // worker: 0 running, 1 ok, -1 failed
    uint8_t rgba[ASSET_THUMB_SIZE * ASSET_THUMB_SIZE * 4];
    const AssetType* type;
    char dir[1100], main_file[1400];
    AssetEntry entry;
    AssetDB* db;
    Scene scene;
    bool scene_valid;
    RenderJob* render;
    void* prep; // thumb_prepare's state, finished on the worker thread
};

static int thumb_worker(void* arg) {
    AssetThumbJob* j = arg;
    if (j->prep) {
        bool ok = j->type->thumb_finish(j->prep, j->rgba, ASSET_THUMB_SIZE);
        tl_atomic_store(&j->state, ok ? 1 : -1);
        return 0;
    }
    AssetThumbCtx c = { j->dir, j->main_file, &j->entry, NULL, ASSET_THUMB_SIZE };
    char err[160];
    bool ok = j->type->thumbnail(&c, j->rgba, err, sizeof err);
    tl_atomic_store(&j->state, ok ? 1 : -1);
    return 0;
}

static bool render_resolve_thumb(RenderJob* job, const Scene* s, uint8_t* rgba) {
    RenderStatus st;
    render_get_status(job, &st);
    if (st.width <= 0 || st.height <= 0) return false;
    uint8_t* img = malloc((size_t)st.width * st.height * 4);
    if (!img) return false;
    ColorView v = render_color_view(&s->render);
    render_resolve(job, &v, img);
    asset_thumb_fit(img, st.width, st.height, rgba, ASSET_THUMB_SIZE);
    free(img);
    return true;
}

AssetThumbJob* asset_thumb_job_start(AssetDB* db, int entry, int samples, int threads) {
    asset_db_index(db);
    if (entry < 0 || entry >= db->entry_count) return NULL;
    const AssetType* t = asset_type_get(db->entries[entry].type);
    if (!asset_type_has_thumb(t)) return NULL;
    AssetThumbJob* j = calloc(1, sizeof *j);
    if (!j) return NULL;
    j->id = db->entries[entry].id;
    j->entry = db->entries[entry];
    j->type = t;
    j->db = db;
    char err[160];
    if (!asset_extract(db, &j->entry, j->dir, sizeof j->dir, j->main_file, sizeof j->main_file, err, sizeof err)) {
        j->mode = -1;
        return j;
    }
    AssetThumbCtx c = { j->dir, j->main_file, &j->entry, db, ASSET_THUMB_SIZE };
    if (!t->thumbnail && t->thumb_prepare && t->thumb_finish) {
        j->prep = t->thumb_prepare(&c, err, sizeof err);
        if (!j->prep) {
            j->mode = -1;
            return j;
        }
        j->thread = tl_thread_start(thumb_worker, j);
        if (j->thread) return j;
        j->mode = t->thumb_finish(j->prep, j->rgba, ASSET_THUMB_SIZE) ? 2 : -1;
        return j;
    }
    if (t->thumbnail) {
        if (t->flags & ASSET_TYPE_THUMB_THREAD) {
            j->thread = tl_thread_start(thumb_worker, j);
            if (j->thread) return j;
        }
        j->mode = t->thumbnail(&c, j->rgba, err, sizeof err) ? 2 : -1;
        return j;
    }
    j->scene_valid = t->thumb_scene(&c, &j->scene, err, sizeof err);
    if (!j->scene_valid) {
        j->mode = -1;
        return j;
    }
    if (samples > 0) j->scene.render.samples = samples;
    j->render = render_start(&j->scene, threads, err, sizeof err);
    j->mode = j->render ? 1 : -1;
    return j;
}

int asset_thumb_job_poll(AssetThumbJob* j, uint8_t* rgba) {
    if (!j) return -1;
    if (j->mode == 0) {
        int s = tl_atomic_load(&j->state);
        if (!s) return 0;
        tl_thread_join(j->thread);
        j->thread = NULL;
        j->mode = s > 0 ? 2 : -1;
    }
    if (j->mode == 1) {
        RenderStatus st;
        render_get_status(j->render, &st);
        if (!st.finished) return 0;
        j->mode = render_resolve_thumb(j->render, &j->scene, j->rgba) ? 2 : -1;
        render_free(j->render);
        j->render = NULL;
    }
    if (j->mode == 2) {
        if (rgba) memcpy(rgba, j->rgba, sizeof j->rgba);
        return 1;
    }
    return -1;
}

AssetId asset_thumb_job_id(const AssetThumbJob* j) { return j->id; }

void asset_thumb_job_free(AssetThumbJob* j) {
    if (!j) return;
    if (j->thread) tl_thread_join(j->thread);
    if (j->prep && j->type->thumb_free) j->type->thumb_free(j->prep);
    if (j->render) render_free(j->render);
    if (j->scene_valid) scene_clear(&j->scene);
    free(j);
}

bool asset_thumb_make(AssetDB* db, int entry, int samples, uint8_t* rgba, char* err, size_t err_cap) {
    AssetThumbJob* j = asset_thumb_job_start(db, entry, samples, tl_cpu_count());
    if (!j) {
        set_err(err, err_cap, TR("Este tipo de asset não tem miniatura"));
        return false;
    }
    int r;
    while ((r = asset_thumb_job_poll(j, rgba)) == 0) tl_sleep_seconds(0.002);
    asset_thumb_job_free(j);
    if (r < 0) set_err(err, err_cap, TR("Não foi possível fazer a miniatura"));
    return r > 0;
}
