// File system helpers the asset libraries need (asset.c, asset_pack.c): folder walks with sizes and dates, nested
// folders, moves, the recycle bin and read-only memory maps. UTF-8 paths on every platform, like platform.h.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct TlDirEntry {
    const char* name; // UTF-8, no folder
    bool is_dir;
    uint64_t size;
    int64_t mtime;    // seconds since 1970 (UTC)
} TlDirEntry;

// Calls fn for every file and folder of dir (one level; "." and ".." left out). False when it can't be read.
bool tl_dir_walk(const char* dir, void (*fn)(void* user, const TlDirEntry* e), void* user);
// Size, modification time and kind of a path. False when it doesn't exist.
bool tl_file_stat(const char* path, uint64_t* size, int64_t* mtime, bool* is_dir);
bool tl_make_dirs(const char* path);              // every missing folder of the path; true if it exists afterwards
bool tl_move_path(const char* src, const char* dst); // a file or a folder; fails when dst exists
bool tl_trash_path(const char* path);             // to the Recycle Bin (Windows; elsewhere removed)
// Removes a folder and everything inside it for good (tests and caches only).
bool tl_remove_tree(const char* path);
int64_t tl_unix_time(void);                       // now, seconds since 1970 (UTC)
// fopen with Windows' share modes: deny_write keeps other processes from writing the file while it is open (a
// library pack has one writer). Elsewhere a plain fopen.
FILE* tl_fopen_share(const char* path, const char* mode, bool deny_write);

// Read-only view of a whole file (NULL when it can't be opened or is empty). The file can still be written and grown
// through another handle; the view keeps the size it was made with.
typedef struct TlFileMap TlFileMap;
TlFileMap* tl_map_file(const char* path, const uint8_t** data, uint64_t* size);
void tl_unmap_file(TlFileMap* m);
// Shows a folder in the system's file manager (Windows' Explorer). False when it can't (or elsewhere).
bool tl_open_folder(const char* dir);
