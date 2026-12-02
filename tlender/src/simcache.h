// The simulations' one cache on disk (plan item S3): a .tlsim file per simulation instance, the same format for every
// simulation type. What a type puts in a frame is its own business (bytes); the file, the folder, resuming a bake that
// was cut short and the memory the baked frames take while they are shown are handled here, once.
//
// The file: a fixed header (type id, instance name, two keys, the frame range) and then one record per frame, appended
// in the order they were simulated and flushed as each one ends:
//
//     header   "TLSIM01\0", version, header size, type[16], name[128], key, key2, start, end
//     record   'TLFR', frame, tag, size, checksum, <size bytes>, 'TLEN'
//
// A record is only counted when its end mark is there, so a bake interrupted in the middle of a frame (the program
// closed, the power went) leaves a file that is valid up to the last whole frame: opening it for writing cuts the torn
// tail and the bake goes on from there. A later record of a frame replaces the earlier one. The checksum is checked
// when the frame is read.
//
// Memory: the frames read from the files (of every cache) stay in memory within one budget for the whole program
// (simcache_set_budget, 1 GB; TLENDER_SIM_CACHE_MB), the least recently shown leaving first. The last frame read of
// each cache always stays, so the pointer simcache_read returns is valid until the next read of the same cache.
//
// Where: "<scene file without extension>_sim/<TYPE>/<instance>.tlsim" next to the .tlend; a scene not saved yet uses
// a folder of this process in the temporary folder, whose files are removed when their cache is closed and moved next
// to the scene when it is saved for the first time (simcache_set_scene_file).
//
// Main thread only (the scene's evaluation and the UI): no locks.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SimCache SimCache;

typedef struct SimCacheInfo {
    char type[16];   // the SimType id ("CLOTH")
    char name[128];  // the instance ("Cubo > Tecido")
    uint64_t key;    // what the frames can be SHOWN with (the type chooses: the topology)
    uint64_t key2;   // what a bake cut short can be CONTINUED with (the type chooses: the settings)
    int start, end;  // the frame range of the bake
    int frames;      // frames of the range that have a record
    bool complete;   // every frame of the range has one
    uint64_t bytes;  // size of the file
} SimCacheInfo;

// The scene's file ("" or NULL: not saved). Caches open in the temporary folder move next to the new file.
void simcache_set_scene_file(const char* tlend_path);
const char* simcache_scene_file(void);
int simcache_generation(void); // changes whenever the scene file does (a type looks for its file again)
// The scene's cache folder and the file of an instance of a type (names made safe for a file name).
void simcache_folder(char* out, int cap);
void simcache_path(const char* type_id, const char* instance, char* out, int cap);

// A new, empty file (replaces one that is there; the folders are made). NULL when it cannot be written.
SimCache* simcache_create(const char* path, const char* type_id, const char* instance, uint64_t key, uint64_t key2, int start, int end);
// An existing file. `write`: the torn tail is cut and new frames may be appended. NULL when there is none or it is not
// a .tlsim.
SimCache* simcache_open(const char* path, bool write);
// Closes it (the frames it holds in memory go). A file in the temporary folder is removed.
void simcache_close(SimCache* c);
// Closes it and removes its file (Free Bake).
void simcache_delete(SimCache* c);
// Only the header and the frame count of a file (the bake queue's "already done").
bool simcache_probe(const char* path, SimCacheInfo* out);
void simcache_remove_file(const char* path);

const SimCacheInfo* simcache_info(const SimCache* c);
const char* simcache_file(const SimCache* c);
bool simcache_has(const SimCache* c, int frame);
uint64_t simcache_tag(const SimCache* c, int frame); // the tag the frame was written with (0 when it is not there)
size_t simcache_size(const SimCache* c, int frame);
// The last frame of the unbroken run of frames from `start` (start - 1 when the first one is missing).
int simcache_last_contiguous(const SimCache* c);

// Appends a frame (two parts written one after the other; data2 may be NULL) and flushes. False when the disk refuses.
bool simcache_write(SimCache* c, int frame, uint64_t tag, const void* data, size_t size, const void* data2, size_t size2);
// The frame's bytes (read from the file when they are not in memory). NULL when it is not there or is damaged. Valid
// until the next simcache_read of this cache.
const void* simcache_read(SimCache* c, int frame, size_t* size);
// Forgets `frame` and every frame written after it (the file is cut there): what was simulated from it is outdated.
void simcache_truncate(SimCache* c, int frame);

// The memory of the frames read from every cache.
void simcache_set_budget(size_t bytes);
size_t simcache_budget(void);
size_t simcache_memory(void);
size_t simcache_memory_of(const SimCache* c);
// How many times a frame was read from a file since the program started (tests: what is in memory is not read again).
uint64_t simcache_disk_reads(void);
