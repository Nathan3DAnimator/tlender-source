// Asset pack (.tlpack): one file holding the assets of a library, without UI (asset.h builds the browser's index on
// top). Layout (little endian):
//
//   [0, 4096)  two header slots (offsets 0 and 128): magic "TLPK", version, generation, index offset/size/codec/hash,
//              end of the valid data, CRC-32 of the slot. A reader takes the valid slot with the highest generation.
//   blocks     each one: 40-byte header ("BLK1", codec, raw size, stored size, 128-bit hash of the raw bytes) + data.
//              Files are cut into chunks of ASSET_PACK_CHUNK bytes; a chunk whose hash already has a block reuses it
//              (the same texture in a hundred materials is stored once). Chunks are deflated (zlib, io_fbx_zlib.c)
//              unless that saves less than 5% (PNG, JPEG); zstd blocks can be read.
//   index      after the blocks: the blocks, the assets (id, type, name, catalog, tags, author, description, source,
//              dates, metadata, dependencies, thumbnail, files and their chunks), the empty folders and the redirects
//              (old id -> new id), deflated when it is under 8 MB.
//
// Writing is incremental and atomic: new blocks go to the end of the data while editing; a commit appends a new index
// and then writes the other header slot (generation + 1) and flushes. A crash before the header leaves the previous
// generation valid (the bytes after its end are reused). Compacting writes a copy with the live blocks only and moves
// it over the file. Reading maps the file (blocks written after the view are read through the file).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define ASSET_PACK_EXT ".tlpack"
#define ASSET_PACK_VERSION 1
#define ASSET_PACK_CHUNK (1u << 20) // file chunk size (dedup unit)

typedef struct AssetHash {
    uint64_t lo, hi;
} AssetHash;

// 128-bit hash of a buffer (two 64-bit lanes; fast, not cryptographic).
AssetHash asset_hash128(const void* data, size_t n, uint64_t seed);
static inline bool asset_hash_eq(AssetHash a, AssetHash b) { return a.lo == b.lo && a.hi == b.hi; }
static inline bool asset_hash_zero(AssetHash a) { return !a.lo && !a.hi; }
void asset_hash_hex(AssetHash h, char out[33]);
bool asset_hash_from_hex(const char* s, AssetHash* out);
uint32_t asset_crc32(const void* data, size_t n);

typedef enum PackCodec { PACK_STORED = 0, PACK_DEFLATE = 1, PACK_ZSTD = 2 } PackCodec;

typedef struct PackBlock {
    uint64_t offset;  // of the block header in the file
    uint64_t stored, raw;
    AssetHash hash;   // of the raw bytes
    uint8_t codec;
    uint32_t refs;    // runtime: chunks and thumbnails using it
} PackBlock;

typedef struct PackFile {
    uint32_t name;    // string offset ("material.tlend", "tex/brick.png")
    uint64_t size;
    uint32_t chunk_first, chunk_count; // in AssetPack.chunks (block indices)
    AssetHash hash;   // of the file's chunk hashes
} PackFile;

typedef struct PackMeta {
    uint32_t key, value; // string offsets ("triangles" = "12", "width" = "1024")
} PackMeta;

typedef struct PackAsset {
    AssetHash id;     // stable (asset.h: random at creation; a loose file's from its path)
    uint32_t type, name, catalog, tags, author, description, source; // string offsets ("" = 0)
    int64_t created, modified; // seconds since 1970
    uint32_t flags;
    int32_t thumb;    // block of the thumbnail (PNG), -1
    uint32_t file_first, file_count; // in AssetPack.files
    uint32_t meta_first, meta_count;
    uint32_t dep_first, dep_count;   // in AssetPack.deps
    uint64_t size;    // bytes of its files
    bool deleted;     // runtime: removed (left out of the next index)
} PackAsset;

typedef struct AssetPack {
    char path[1024];  // "" for a pack in memory
    bool writable;
    bool dirty;       // changes not committed
    uint64_t generation;
    // String arena: offset 0 is "".
    char* str;
    uint32_t str_len, str_cap;
    PackBlock* blocks;
    uint32_t block_count, block_cap;
    uint32_t* chunks;
    uint32_t chunk_count, chunk_cap;
    PackFile* files;
    uint32_t file_count, file_cap;
    PackMeta* metas;
    uint32_t meta_count, meta_cap;
    AssetHash* deps;
    uint32_t dep_count, dep_cap;
    PackAsset* assets;
    uint32_t asset_count, asset_cap;
    uint32_t* folders; // empty folders (catalog paths, string offsets) kept by the library
    uint32_t folder_count, folder_cap;
    AssetHash* redirects; // pairs: old id, new id
    uint32_t redirect_count, redirect_cap;
    // Runtime
    uint32_t* id_table; // open addressing: asset index + 1 (0 empty)
    uint32_t id_table_cap;
    uint32_t* hash_table; // block hash -> block index + 1
    uint32_t hash_table_cap;
    uint64_t data_end;  // where the next block goes
    uint64_t index_end; // end of the committed index (the file's valid size)
    struct TlFileMap* map;
    const uint8_t* map_data;
    uint64_t map_size;
    FILE* wf;           // the writer (opened on the first change, denies other writers)
    uint8_t* mem;       // a pack in memory: its bytes
    uint64_t mem_len, mem_cap;
} AssetPack;

static inline const char* pack_str(const AssetPack* p, uint32_t off) { return off < p->str_len ? p->str + off : ""; }

// Opens a pack file. writable: changes may be committed (the file is created when missing; another process writing
// it makes the open fail). False with a translated message.
AssetPack* asset_pack_open(const char* path, bool writable, char* err, size_t err_cap);
// A pack held in memory (the built-in library is made in code): writable until asset_pack_freeze.
AssetPack* asset_pack_new_memory(void);
// A pack read from bytes (copied), read-only. NULL when they aren't a pack.
AssetPack* asset_pack_open_bytes(const void* data, size_t n, char* err, size_t err_cap);
void asset_pack_close(AssetPack* p); // without committing

uint32_t asset_pack_intern(AssetPack* p, const char* s); // a string offset (copies s)
int asset_pack_find(const AssetPack* p, AssetHash id);   // asset index, -1 (deleted ones too)
// Follows the redirects (an asset moved between libraries or replaced keeps answering to its old id).
AssetHash asset_pack_resolve(const AssetPack* p, AssetHash id);
bool asset_pack_add_redirect(AssetPack* p, AssetHash from, AssetHash to);

// A new asset with no files (strings copied). Returns its index, -1 without memory or when the id exists.
int asset_pack_add_asset(AssetPack* p, AssetHash id, const char* type, const char* name);
// Sets one of the asset's strings (a pointer to one of PackAsset's string fields).
void asset_pack_set_str(AssetPack* p, int asset, uint32_t* field, const char* s);
// Appends a file to the asset (chunked, deduplicated, compressed when it helps; the chunks are compressed in
// parallel). False on a write error.
bool asset_pack_add_file(AssetPack* p, int asset, const char* name, const void* data, size_t n, bool compress);
bool asset_pack_set_meta(AssetPack* p, int asset, const char* key, const char* value); // replaces the key's value
const char* asset_pack_meta(const AssetPack* p, int asset, const char* key); // NULL
bool asset_pack_set_deps(AssetPack* p, int asset, const AssetHash* deps, int n);
bool asset_pack_set_thumb(AssetPack* p, int asset, const void* png, size_t n); // NULL/0 clears
void asset_pack_delete(AssetPack* p, int asset);
bool asset_pack_change_id(AssetPack* p, int asset, AssetHash id); // false when the id is taken
// A copy of src's asset into p with its files (blocks copied as stored, deduplicated against p's). -1 on failure.
int asset_pack_copy_asset(AssetPack* p, const AssetPack* src, int asset);
bool asset_pack_add_folder(AssetPack* p, const char* path);
bool asset_pack_remove_folder(AssetPack* p, const char* path);

// Reading (malloc'd bytes, caller frees; NULL on a damaged block).
uint8_t* asset_pack_read_block(AssetPack* p, uint32_t block, size_t* n);
uint8_t* asset_pack_read_file(AssetPack* p, int asset, uint32_t file, size_t* n);
int asset_pack_file_find(const AssetPack* p, int asset, const char* name); // file index inside the asset, -1
// Checks every block's hash (false and the first damaged block's index in *bad when one fails).
bool asset_pack_verify(AssetPack* p, uint32_t* bad);

// Writes the index and the header (incremental). A memory pack keeps its bytes (asset_pack_bytes).
bool asset_pack_commit(AssetPack* p, char* err, size_t err_cap);
// Rewrites the file with the live blocks only (commits first). Bytes reclaimed in *saved.
bool asset_pack_compact(AssetPack* p, uint64_t* saved, char* err, size_t err_cap);
// The committed bytes of a memory pack.
const uint8_t* asset_pack_bytes(const AssetPack* p, size_t* n);

typedef struct PackStats {
    uint64_t file_size, live_bytes, dead_bytes, raw_bytes; // raw: what the live assets' files add up to
    uint32_t assets, blocks, live_blocks;
} PackStats;
void asset_pack_stats(const AssetPack* p, PackStats* st);
