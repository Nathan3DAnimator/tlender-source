// Packed files (suggestion #159, Blender's File > External Data > Pack Resources): files kept inside the .tlend.
//
// A packed file has a copy in the cache folder (<config>/packed/<hash>_<name>), made when it is packed or when a .tlend
// that carries it is opened. Every reader that opens the file's path (tl_fopen, tl_fopen_share, tl_map_file and the
// Media Foundation readers of videos and sounds) goes to that copy instead (packfile_redirect), so the scene keeps its
// paths as they were and a packed texture, sound or video works on a computer that does not have the original.
// The .tlend carries the bytes after its scenes ("tlpacked", fileio.c), only the files the saved scene uses.
//
// No Scene here (the platform layer calls it): extdata.h walks the scene's paths. Thread-safe (a spin lock).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PACKFILE_PATH_LEN 1024
// Paths that start with this are no file on any disk (the images the MCP server's image_create receives inline): their
// packed copy is the only one there is.
#define PACKFILE_VIRTUAL_PREFIX "tlmcp:/"

typedef struct PackedInfo {
    char path[PACKFILE_PATH_LEN];  // the path the scene uses (absolute, UTF-8)
    char cache[PACKFILE_PATH_LEN]; // the copy the readers open
    uint64_t size;
    uint64_t hash;                 // packfile_hash of the whole file
} PackedInfo;

// When path is packed: its copy in out (true). Called by the file openers; quick when nothing is packed.
bool packfile_redirect(const char* path, char* out, size_t cap);
// Packs the file at path (copies it into the cache). True when it is packed afterwards (already packed: true).
bool packfile_add(const char* path, char* err, size_t err_cap);
// Registers a copy already in the cache (a .tlend being opened).
bool packfile_add_cached(const char* path, const char* cache, uint64_t size, uint64_t hash);
bool packfile_is_packed(const char* path);
bool packfile_find(const char* path, PackedInfo* out);
bool packfile_remove(const char* path);                   // unpacked (the cache copy stays for other files)
bool packfile_rename(const char* old_path, const char* new_path);
int packfile_count(void);
bool packfile_get(int index, PackedInfo* out);
void packfile_clear(void);                                // File > New / Open
// The loads stamp what they register: after opening a file, only its packed files stay (an earlier file's packed
// copy must not stand for a path the new file has on disk).
uint32_t packfile_stamp_begin(void);                      // a new stamp for the adds of this thread from now on
void packfile_stamp_end(void);
uint32_t packfile_last_stamp(void);                       // the stamp of the last load that ended
void packfile_keep_stamp(uint32_t stamp);                 // removes the entries of other stamps

// The cache folder (made when missing).
bool packfile_cache_dir(char* out, size_t cap);
// 64-bit hash of a whole file (size: its size); 0 and false when it can't be read.
bool packfile_hash_file(const char* path, uint64_t* hash, uint64_t* size);
uint64_t packfile_hash(const void* data, size_t len, uint64_t seed);

// Copies n bytes of f into a new file at path (written through a .tmp). The bytes are always consumed.
bool packfile_write_from(FILE* f, uint64_t n, const char* path);
// Appends the whole file at path to f.
bool packfile_copy_into(FILE* f, const char* path, uint64_t size);
// Compares two paths as the file system does (case and / \ ignored on Windows).
bool packfile_same_path(const char* a, const char* b);
