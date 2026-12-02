// Asset libraries (like Unreal's Content Browser data and Blender's asset libraries), without UI: the libraries, the
// registered asset types, an in-memory index of every asset for searching, the folder tree, favorites and
// collections, and the operations (add, import, rename, move, delete, migrate, apply). The browser (asset_browser.c)
// and the app (app_assets.c) sit on top; tests use it directly.
//
// Libraries: the built-in one (made in code, read-only), the user's (Preferences; %APPDATA%\Tlender\Library by
// default, more can be added), and the project's (the "Assets" folder next to the open .tlend). A library is a folder:
// its assets live in one pack (library.tlpack, asset_pack.h: deduplicated, compressed blocks) and the loose files of
// the folder whose extension a registered type claims (images, models...) show up as assets too, their folders as
// folders. Asset ids are stable (random for packed assets, from the path for loose files); moving or renaming keeps
// the id, and a loose file that moves leaves a redirect in the pack (Unreal's redirectors) so references follow.
//
// Types are registered (asset_type_register) by the modules that know the data: asset_types.c registers Tlender's
// (objects, materials, images, HDRIs, poses and actions, model files); the texturing module adds its own (texture
// materials, smart materials, smart masks, alphas, brushes) with its categories. A type gives its apply function
// (what dropping or double-clicking the asset does), how to make its thumbnail (from the files on a worker thread, or a
// small preview scene the path tracer renders) and optional metadata (resolution, triangles) for the search.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "asset_pack.h"

struct Scene;
struct NodeTree;

typedef AssetHash AssetId;

#define ASSET_MAX_LIBRARIES 16
#define ASSET_MAX_TYPES 64
#define ASSET_MAX_CATEGORIES 32
#define ASSET_THUMB_SIZE 192 // thumbnails are stored at this size (square, RGBA PNG)
#define ASSET_PACK_NAME "library.tlpack"
#define ASSET_MAIN_FILE_LEN 260

typedef enum AssetLibKind { ASSET_LIB_BUILTIN = 0, ASSET_LIB_USER, ASSET_LIB_PROJECT, ASSET_LIB_CUSTOM } AssetLibKind;

// --- Types -------------------------------------------------------------------------------------------------------------

typedef enum AssetTarget {
    ASSET_TARGET_SCENE = 0, // the viewport (objects go to `location`), or a double click in the browser
    ASSET_TARGET_OBJECT,    // dropped on `object` (a material goes to its slot)
    ASSET_TARGET_SLOT,      // a material slot (`object`, `slot`) in Properties
    ASSET_TARGET_NODES,     // the Shader Editor: `nodes` at `node_pos`
    ASSET_TARGET_CUSTOM,    // the caller's own target in `custom` (a module's types)
} AssetTarget;

struct AssetDB;
struct AssetEntry;

typedef struct AssetApplyCtx {
    struct Scene* scene;
    int target;              // AssetTarget
    int object;              // the object it lands on (-1: the active one, where the type needs one)
    int slot;                // material slot of `object` (-1: the active slot, a new one when it has none)
    bool has_location;
    float location[3];       // where new objects go (surface under the mouse, the 3D cursor)
    struct NodeTree* nodes;  // ASSET_TARGET_NODES
    float node_pos[2];
    void* custom;            // ASSET_TARGET_CUSTOM
    // Filled by asset_apply before the type's function runs:
    const char* dir;         // folder with the asset's files (extracted from the pack, or the loose file's folder)
    const char* main_file;   // full path of the main file (the first file of the asset)
    const struct AssetEntry* entry;
    struct AssetDB* db;
} AssetApplyCtx;

typedef struct AssetApplyResult {
    int objects_added;       // new objects, appended at the end of the scene's list
    int material;            // the material made or assigned, -1
    int image;               // index in the scene's image list, -1
    int action;              // action slot, -1
    const char* undo_label;  // msgid of the undo step (the type's name by default)
} AssetApplyResult;

typedef struct AssetThumbCtx {
    const char* dir, *main_file; // as in AssetApplyCtx
    const struct AssetEntry* entry;
    struct AssetDB* db;
    int size;                // ASSET_THUMB_SIZE
} AssetThumbCtx;

// Metadata a type reads from a file at import (shown in the browser, searchable as Key>=Value).
#define ASSET_META_MAX 8
typedef struct AssetMetaList {
    int count;
    char key[ASSET_META_MAX][24];
    char value[ASSET_META_MAX][64];
} AssetMetaList;
void asset_meta_add(AssetMetaList* m, const char* key, const char* fmt, ...);

typedef enum AssetTypeFlags {
    ASSET_TYPE_DROP_VIEWPORT = 1u << 0, // can be dropped on the empty viewport (objects, models)
    ASSET_TYPE_DROP_OBJECT = 1u << 1,   // on an object (materials, images as textures, poses)
    ASSET_TYPE_DROP_NODES = 1u << 2,    // on the Shader Editor
    ASSET_TYPE_DROP_SLOT = 1u << 3,     // on a material slot
    ASSET_TYPE_THUMB_THREAD = 1u << 4,  // `thumbnail` may run on a worker thread (only reads the files)
} AssetTypeFlags;

typedef struct AssetType {
    char id[32];             // stable, stored in the packs ("object", "material"...)
    const char* name;        // msgid
    const char* category;    // the Shelf category id (asset_category_register)
    int icon;                // IconId (ui.h) for the list and the placeholder thumbnail
    uint32_t color;          // ImGui ABGR color of the type strip (Unreal's asset type colors)
    const char* extensions;  // loose files of this type, ';'-separated without dots ("png;jpg"); NULL: packed only
    uint32_t flags;          // AssetTypeFlags
    // What dropping / double-clicking does. False with a translated message.
    bool (*apply)(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap);
    // Thumbnail from the files: RGBA size * size, top row first (transparent where empty).
    bool (*thumbnail)(const AssetThumbCtx* c, uint8_t* rgba, char* err, size_t err_cap);
    // Or a preview scene (asset + camera + lights) that the path tracer renders at the thumbnail size.
    bool (*thumb_scene)(const AssetThumbCtx* c, struct Scene* out, char* err, size_t err_cap);
    // Or in two steps: thumb_prepare on the main thread (reads what only the main thread may: caches, the library),
    // then thumb_finish on a worker thread with that state alone (rgba as `thumbnail`), then thumb_free (any thread).
    void* (*thumb_prepare)(const AssetThumbCtx* c, char* err, size_t err_cap);
    bool (*thumb_finish)(void* state, uint8_t* rgba, int size);
    void (*thumb_free)(void* state);
    // Metadata of a file being imported (NULL data: read `path`).
    void (*describe)(const char* path, const uint8_t* data, size_t n, AssetMetaList* out);
    // Files a main file needs next to it (a .gltf's .bin and textures, an .obj's .mtl and its maps), relative to the
    // main file's folder: imported into the asset with it and extracted beside it. Returns how many.
    int (*companions)(const char* path, char (*out)[ASSET_MAIN_FILE_LEN], int cap);
    void* user;
} AssetType;

// Registers a type (copied; strings must live). Returns its index, or the existing one with the same id (replaced),
// -1 when the table is full.
int asset_type_register(const AssetType* t);
int asset_type_count(void);
const AssetType* asset_type_get(int index);
int asset_type_find(const char* id);                 // -1
// Whether the type can make a thumbnail (thumbnail, thumb_scene or thumb_prepare + thumb_finish).
bool asset_type_has_thumb(const AssetType* t);
int asset_type_for_extension(const char* path_or_ext); // the type claiming a file's extension, -1
// Tlender's own types (asset_types.c); once, at startup and in tests.
void asset_types_register_builtin(void);

// Shelf categories (Substance Painter's shelf: Materials, Smart materials, Smart masks, Brushes, Alphas...). Types
// name theirs; the built-in list follows the shelf and the texturing module's types fill the ones Tlender lacks.
typedef struct AssetCategory {
    char id[32];
    const char* name; // msgid
    int icon;
} AssetCategory;
int asset_category_register(const char* id, const char* name, int icon);
int asset_category_count(void);
const AssetCategory* asset_category_get(int index);
int asset_category_find(const char* id);

// --- Libraries and the index ---------------------------------------------------------------------------------------------

typedef struct AssetLoose {
    uint32_t path;           // relative path in the library ('/' separators), in the library's loose_str
    uint64_t size;
    int64_t mtime;
    AssetId id;
} AssetLoose;

typedef struct AssetLibrary {
    char name[64];
    char path[1024];         // the folder ("" for the built-in library)
    int kind;                // AssetLibKind
    bool enabled;
    bool writable;           // its pack can be changed (a folder we can write to)
    AssetPack* pack;         // its pack (created on the first write), NULL
    // Loose files of the folder (scanned) and its subfolders (relative paths, even empty ones)
    AssetLoose* loose;
    int loose_count, loose_cap;
    uint32_t* loose_dirs;
    int loose_dir_count, loose_dir_cap;
    char* loose_str;
    uint32_t loose_str_len, loose_str_cap;
    char error[160];         // why it couldn't be read ("" ok)
} AssetLibrary;

typedef enum AssetEntryFlags {
    ASSET_LOOSE = 1u << 0,    // a loose file of the library folder (else in the pack)
    ASSET_FAVORITE = 1u << 1,
} AssetEntryFlags;

typedef struct AssetEntry {
    AssetId id;
    int16_t library, type;   // type -1: unknown (registered by a module not loaded)
    int32_t pack_asset;      // index in the library's pack, -1
    int32_t loose;           // index in the library's loose files, -1
    uint32_t name, catalog, tags, author, ext; // db strings (catalog: "Materials/Metal", '/' separators)
    uint32_t haystack;       // folded name + tags + catalog + type + author + description (search)
    uint64_t size;
    int64_t modified;
    uint32_t flags;          // AssetEntryFlags
    int32_t folder;          // node of the folder tree
} AssetEntry;

typedef struct AssetFolder {
    uint32_t name, path;     // db strings ("Metal", "Materials/Metal")
    int library;
    int parent, first_child, next_sibling; // -1
    int pre, end;            // pre-order numbers: a node's subtree is [pre, end)
    int count, total;        // assets directly inside / in the subtree
} AssetFolder;

typedef struct AssetCollection {
    char name[64];
    uint32_t color;          // ImGui ABGR
    AssetId* ids;
    int count, cap;
} AssetCollection;

typedef enum AssetSort { ASSET_SORT_NAME = 0, ASSET_SORT_TYPE, ASSET_SORT_DATE, ASSET_SORT_SIZE, ASSET_SORT_COUNT } AssetSort;

typedef struct AssetDB {
    AssetLibrary libs[ASSET_MAX_LIBRARIES];
    int lib_count;
    // The index (rebuilt when a library changes; asset_db_index)
    AssetEntry* entries;
    int entry_count, entry_cap;
    char* str;
    uint32_t str_len, str_cap;
    AssetFolder* folders;    // one root per library (path ""), then its folders
    int folder_count, folder_cap;
    int* sorted[ASSET_SORT_COUNT]; // entry indices sorted by each key (made when first asked)
    uint32_t* id_table;      // entry index + 1, open addressing on the id
    uint32_t id_table_cap;
    bool index_dirty;
    uint32_t revision;       // bumps every time the index or an entry changes (UI caches)
    // User state: favorites and collections (assets of every library, by id), saved in user_state_path
    AssetId* favorites;
    int favorite_count, favorite_cap;
    AssetCollection* collections;
    int collection_count, collection_cap;
    char user_state_path[1024];
    bool user_state_dirty;
    // Cache folder: files of packed assets extracted for the importers (<cache>/files/<hash>/) and the thumbnail
    // cache pack of the read-only libraries and the loose files (<cache>/thumbs.tlpack)
    char cache_dir[1024];
    AssetPack* thumb_cache;
} AssetDB;

void asset_db_init(AssetDB* db, const char* cache_dir, const char* user_state_path);
void asset_db_free(AssetDB* db);      // commits nothing (asset_db_flush first)
// Adds a library (kind ASSET_LIB_BUILTIN: path is ignored and the pack is the built-in one, asset_builtin.c). Its
// pack is opened (writable when the folder can be written) and its loose files are scanned. Returns its index.
int asset_db_add_library(AssetDB* db, const char* name, const char* path, int kind);
// A library made from a pack the caller already has (tests, the built-in one); the db owns it afterwards.
int asset_db_add_pack_library(AssetDB* db, const char* name, AssetPack* pack, int kind);
void asset_db_remove_library(AssetDB* db, int lib);
int asset_db_find_library(const AssetDB* db, int kind);   // the first of a kind, -1
// Scans the folder again and reloads the pack (files changed outside Tlender).
bool asset_db_refresh(AssetDB* db, int lib);
// Commits every changed pack and the user state. False with the first error.
bool asset_db_flush(AssetDB* db, char* err, size_t err_cap);
// The index up to date (rebuilt if a library changed). Cheap when nothing changed.
void asset_db_index(AssetDB* db);
static inline const char* asset_str(const AssetDB* db, uint32_t off) { return off < db->str_len ? db->str + off : ""; }
int asset_db_find(AssetDB* db, AssetId id); // entry index (following redirects), -1
const AssetType* asset_entry_type(const AssetEntry* e); // NULL when unknown
const char* asset_entry_meta(AssetDB* db, const AssetEntry* e, const char* key); // NULL
const char* asset_entry_description(AssetDB* db, const AssetEntry* e);
// The entry's dependencies (ids) and the entries that depend on it (Unreal's Reference Viewer, one level).
int asset_entry_dependencies(AssetDB* db, const AssetEntry* e, AssetId* out, int cap);
int asset_entry_referencers(AssetDB* db, const AssetEntry* e, int* out, int cap);
// The full path of a loose entry's file, "" for packed ones.
void asset_entry_loose_path(const AssetDB* db, const AssetEntry* e, char* out, size_t cap);
// The folder node of a library + catalog path (-1).
int asset_db_folder_find(AssetDB* db, int lib, const char* path);

// --- Search --------------------------------------------------------------------------------------------------------------
// Unreal's advanced search syntax over the folded text (case and accents ignored):
//   words are ANDed (also AND, &, &&); OR, |, ||; NOT, ! and a leading - negate; parentheses group;
//   "quoted text" (or 'quoted') matches as one piece; +word matches the whole field exactly; word... starts with,
//   ...word ends with;
//   Key=Value, Key!=Value (also :) on name, path (catalog and library), type (class), tag / collection, author, lib,
//   ext, fav (fav=1); Key<Value, <=, >, >= on size (bytes, "2MB", "500KB") and numeric metadata (triangles, width...).
typedef struct AssetQuery {
    const char* text;        // NULL or "": everything
    uint64_t type_mask;      // bit per type index; 0: all types
    uint32_t library_mask;   // bit per library; 0: all
    int folder;              // folder node, -1: every folder
    bool recursive;          // the folder's subfolders too
    bool favorites;          // favorites only
    int collection;          // -1
    const char* category;    // Shelf category id, NULL
    int sort;                // AssetSort
    bool descending;
} AssetQuery;
void asset_query_default(AssetQuery* q);
// Indices of the matching entries in sort order into out (up to cap). Returns how many match (may be more than cap),
// or -1 with a translated message on a syntax error.
int asset_search(AssetDB* db, const AssetQuery* q, int* out, int cap, char* err, size_t err_cap);

// --- Writing -------------------------------------------------------------------------------------------------------------
// A new asset id (random).
AssetId asset_new_id(void);
typedef struct AssetFileIn {
    const char* name;        // inside the asset ("material.tlend", "tex/brick.png"); the first one is the main file
    const void* data;
    size_t size;
    bool compress;           // false for formats that are compressed already (PNG, JPEG...)
} AssetFileIn;
typedef struct AssetNew {
    const char* type;        // type id
    const char* name;
    const char* catalog;     // folder ("" the library's root)
    const char* tags;        // comma-separated
    const char* author, *description, *source;
    const AssetFileIn* files;
    int file_count;
    const AssetId* deps;
    int dep_count;
    const AssetMetaList* meta;
    const uint8_t* thumb_rgba; // ASSET_THUMB_SIZE square, NULL: made later
} AssetNew;
// Adds a packed asset to a library (its pack is created when missing). Returns the new entry's index (the index is
// rebuilt), -1 with a translated message.
int asset_add(AssetDB* db, int lib, const AssetNew* a, AssetId* out_id, char* err, size_t err_cap);
// Imports files or folders (recursively, keeping the subfolders under `catalog`) as packed assets of the types that
// claim their extensions. Returns how many were added (files of no type are skipped).
int asset_import_paths(AssetDB* db, int lib, const char* const* paths, int count, const char* catalog, char* err,
                       size_t err_cap);
bool asset_rename(AssetDB* db, int entry, const char* name, char* err, size_t err_cap);
// Moves to another folder of the same library (a loose file moves on disk and leaves a redirect).
bool asset_move(AssetDB* db, int entry, const char* catalog, char* err, size_t err_cap);
bool asset_set_tags(AssetDB* db, int entry, const char* tags, char* err, size_t err_cap);
bool asset_set_info(AssetDB* db, int entry, const char* author, const char* description, char* err, size_t err_cap);
// Deletes the asset (a loose file goes to the Recycle Bin).
bool asset_delete(AssetDB* db, int entry, char* err, size_t err_cap);
// Copies assets (and, with deps, everything they depend on) to another library, keeping their ids (Unreal's Migrate).
// Returns how many were copied.
int asset_migrate(AssetDB* db, const int* entries, int count, int dst_lib, bool deps, char* err, size_t err_cap);
// Folders: an empty folder is kept by the library; renaming / deleting moves / deletes everything inside.
bool asset_folder_add(AssetDB* db, int lib, const char* path, char* err, size_t err_cap);
bool asset_folder_rename(AssetDB* db, int lib, const char* path, const char* new_path, char* err, size_t err_cap);
bool asset_folder_delete(AssetDB* db, int lib, const char* path, char* err, size_t err_cap);
// Compacts the library's pack (dead blocks reclaimed). Bytes saved in *saved.
bool asset_library_compact(AssetDB* db, int lib, uint64_t* saved, char* err, size_t err_cap);
bool asset_library_writable(const AssetDB* db, int lib);

// --- Favorites and collections ------------------------------------------------------------------------------------------
bool asset_is_favorite(const AssetDB* db, AssetId id);
void asset_set_favorite(AssetDB* db, AssetId id, bool on);
int asset_collection_add(AssetDB* db, const char* name); // index (an existing one with the name), -1
void asset_collection_remove(AssetDB* db, int c);
bool asset_collection_rename(AssetDB* db, int c, const char* name);
bool asset_collection_has(const AssetDB* db, int c, AssetId id);
void asset_collection_set(AssetDB* db, int c, AssetId id, bool in);
bool asset_user_state_save(AssetDB* db);
bool asset_user_state_load(AssetDB* db);

// --- Reading and applying ------------------------------------------------------------------------------------------------
// The bytes of one of a packed entry's files (malloc'd), or a loose entry's file.
uint8_t* asset_read_file(AssetDB* db, const AssetEntry* e, int file, size_t* n);
int asset_file_count(AssetDB* db, const AssetEntry* e);
const char* asset_file_name(AssetDB* db, const AssetEntry* e, int file);
// The entry's files on disk: a loose file's own folder, or the pack's files extracted once to the cache (by content,
// so an unchanged asset is extracted once). dir and main_file get the paths. False with a translated message.
bool asset_extract(AssetDB* db, const AssetEntry* e, char* dir, size_t dir_cap, char* main_file, size_t main_cap,
                   char* err, size_t err_cap);
// Runs the entry's type apply function (files extracted first). The ctx fields up to `custom` come from the caller.
bool asset_apply(AssetDB* db, int entry, AssetApplyCtx* ctx, AssetApplyResult* r, char* err, size_t err_cap);
// The same for a file on disk that is no asset (a file dropped from Windows): the type claiming its extension.
bool asset_apply_file(AssetDB* db, const char* path, AssetApplyCtx* ctx, AssetApplyResult* r, char* err, size_t err_cap);

// --- Thumbnails ----------------------------------------------------------------------------------------------------------
// The stored thumbnail (PNG bytes, malloc'd) of an entry: in its pack, else in the cache. NULL when none yet.
uint8_t* asset_thumb_png(AssetDB* db, const AssetEntry* e, size_t* n);
bool asset_has_thumb(AssetDB* db, const AssetEntry* e);
// Stores a thumbnail (RGBA ASSET_THUMB_SIZE square): into the entry's pack when writable, else the cache.
bool asset_thumb_store(AssetDB* db, const AssetEntry* e, const uint8_t* rgba);
// Makes the thumbnail synchronously (the type's thumbnail, or its preview scene rendered on the CPU with `samples`).
// False when the type has no way (an icon is shown) or it failed.
bool asset_thumb_make(AssetDB* db, int entry, int samples, uint8_t* rgba, char* err, size_t err_cap);
// Fits an RGBA image into the thumbnail square (box filter, centered, transparent margins).
void asset_thumb_fit(const uint8_t* src, int w, int h, uint8_t* rgba, int size);
// Makes a thumbnail without blocking (the app's background thumbnails): a worker thread for the types whose thumbnail
// only reads files, a path tracer job (CPU, `threads`) for preview scenes. Poll returns 0 while running, 1 with the
// RGBA in rgba (stored with asset_thumb_store by the caller), -1 when it failed or the type has no thumbnail.
typedef struct AssetThumbJob AssetThumbJob;
AssetThumbJob* asset_thumb_job_start(AssetDB* db, int entry, int samples, int threads);
int asset_thumb_job_poll(AssetThumbJob* j, uint8_t* rgba);
AssetId asset_thumb_job_id(const AssetThumbJob* j);
void asset_thumb_job_free(AssetThumbJob* j); // cancels a job in flight

// --- Text helpers --------------------------------------------------------------------------------------------------------
// "1.2 MB", "340 KB", "12 B"
void asset_format_size(uint64_t bytes, char* out, size_t cap);
// The last part of a catalog path ("Materials/Metal" -> "Metal"), the whole string without '/'.
const char* asset_path_leaf(const char* path);
