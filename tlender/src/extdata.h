// External data of a scene (Blender's BKE_bpath + File > External Data): every file path the scene keeps — the
// textures of the Image Texture / Environment nodes and the image list, reference images, the video editor's movies,
// images and sounds, movie clips, volume (.vdb) files, Alembic caches and fonts — walked in one place.
//
// What uses it: the relative paths of the .tlend (#160, fileio.c), Pack / Unpack (#159, packfile.h), the list in the
// External Data window and the search for missing files (assetfind.h). No UI here (also in the tests).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "packfile.h"

struct Scene;

typedef enum ExtKind {
    EXT_IMAGE = 0,
    EXT_VIDEO,
    EXT_SOUND,
    EXT_VOLUME,
    EXT_CACHE,  // Alembic / USD caches (never packed)
    EXT_CLIP,   // movie clips of the tracking
    EXT_FONT,
    EXT_KIND_COUNT
} ExtKind;

// One path of the scene, editable in place (path has cap bytes).
typedef struct ExtRef {
    char* path;
    size_t cap;
    ExtKind kind;
    bool sequence; // a file per frame (path: the first one)
    bool tiled;    // a UDIM pattern ("<UDIM>"): the files are its tiles
    const struct SceneImage* image; // the image of the list for a tiled pattern (its tiles), else NULL
} ExtRef;

typedef void (*ExtFn)(void* user, ExtRef* r);

// Calls fn on every file path of the scene and of its parked scenes (scene_set.h). Empty paths, generated images and
// names that are not files are left out.
void extdata_foreach(struct Scene* s, ExtFn fn, void* user);

// The files of the scene, each once (a UDIM pattern: one entry per tile file).
typedef struct ExtFile {
    char path[PACKFILE_PATH_LEN];    // the file
    char pattern[PACKFILE_PATH_LEN]; // what the scene stores (the UDIM pattern of a tile; else = path)
    ExtKind kind;
    int users;
    bool sequence, tiled;
    bool packed;  // packfile_is_packed
    bool present; // on disk (or packed)
} ExtFile;

typedef struct ExtList {
    ExtFile* files;
    int count, cap;
    int missing, packed;
} ExtList;

void extdata_list(struct Scene* s, ExtList* out); // out is reset
void extdata_list_free(ExtList* l);

const char* extdata_kind_name(ExtKind k); // msgid ("Imagem", "Vídeo"...)
ExtKind extdata_kind_of_path(const char* path, ExtKind fallback); // by the extension
bool extdata_packable(const ExtFile* f);  // images, videos, sounds, volumes, clips and fonts that are single files
bool extdata_file_present(const char* path); // packed, or a file on disk

// Every path equal to old_path becomes new_path (the packed entry follows). Returns how many changed.
int extdata_rename(struct Scene* s, const char* old_path, const char* new_path);
// Every path inside the folder old_dir moves to new_dir (a moved project folder). Returns how many changed.
int extdata_rebase(struct Scene* s, const char* old_dir, const char* new_dir);

// Pack: every packable file present (files: how many packed now; failed: how many could not be read).
int extdata_pack_all(struct Scene* s, int* failed);
bool extdata_pack_one(struct Scene* s, const char* path);

// Blender's Unpack modes.
typedef enum UnpackMode {
    UNPACK_USE_LOCAL = 0,  // "//textures/<name>" (and //sounds, //videos...): the file there, written when missing
    UNPACK_WRITE_LOCAL,    // the same, written over
    UNPACK_USE_ORIGINAL,   // the original path, written when missing
    UNPACK_WRITE_ORIGINAL, // the original path, written over
    UNPACK_REMOVE,         // the packed copy dropped, the path as it is (Blender's "Remove Pack")
    UNPACK_MODE_COUNT
} UnpackMode;
const char* extdata_unpack_mode_name(UnpackMode m); // msgid

// tlend_path: the .tlend the local folders are beside ("" or NULL: they need a saved file; the original location is
// used instead). Returns false (err: msgid) when the file could not be written.
bool extdata_unpack_one(struct Scene* s, const char* path, UnpackMode mode, const char* tlend_path, char* err, size_t cap);
int extdata_unpack_all(struct Scene* s, UnpackMode mode, const char* tlend_path, int* failed);
// The folder of the local copies of a kind ("textures", "sounds", "videos", "volumes", "clips", "fonts").
const char* extdata_local_folder(ExtKind k);

// How many of the scene's paths are inside the .tlend's folder (what the relative paths change).
int extdata_count_under(struct Scene* s, const char* tlend_path);
