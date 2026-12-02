// Generic .blend writer over a template file (blend_export.c is its user).
//
// The template is a .blend saved by the target Blender version (tools/blend_template.py): its SDNA catalog becomes the
// written file's, and its structs are the prototypes of what is written. Data is built as output blocks; a struct is
// either new (zeroed) or cloned from a template instance (with the DATA blocks it reaches, so every default and every
// sub-struct the version expects comes along), then changed member by member BY NAME through the template's SDNA.
// The same conversion code therefore writes every Blender version's own layout; a member a version lacks is skipped.
//
// Addresses are unique ids (as Blender 4.x/5.x write). Each output block belongs to an ID block (its group); when the
// file is written, an ID is followed only by the DATA blocks of its group it still reaches through pointers, so
// cloned data that was replaced is dropped.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "blend_read.h"

typedef struct BwBlock {
    uint32_t code;      // ID code ("OB\0\0") or DATA, GLOB, REND
    int sdna;           // struct index in the template's SDNA (0: raw data)
    uint64_t addr;      // address id written as the block's old pointer
    size_t len, nr;
    uint8_t* data;      // owned
    int group;          // index of the ID block this DATA belongs to (-1: header blocks, IDs themselves)
    bool mark;          // reached from its ID (write pass)
} BwBlock;

typedef struct BlendWriter {
    const BlendFile* tpl;
    int* tpl_group;         // per template block: the index of its ID block (-1 for header blocks)
    BwBlock* blocks;
    int count, cap;
    uint64_t next_addr;
    int group;              // ID block new DATA blocks go to (-1: none yet)
    // address -> block index (open addressing)
    uint64_t* hkey;
    int* hval;
    size_t hcap;
    // members asked for by name that the template's struct does not have (debugging; TLENDER_BLEND_DEBUG prints)
    int missing;
} BlendWriter;

// A struct instance in an output block.
typedef struct BwRef {
    BlendWriter* w;
    const BlendStruct* st;
    uint8_t* p;
    uint64_t addr;          // its address (block address + offset)
} BwRef;

static inline bool bw_ok(BwRef r) { return r.p != NULL && r.st != NULL; }

bool bw_init(BlendWriter* w, const BlendFile* tpl);
void bw_free(BlendWriter* w);

// --- Template lookups ---------------------------------------------------------------------------------------------
// ID block of the template by its full name ("OBTplMesh"), NULL when missing.
const BlendBlock* bw_tpl_id(const BlendWriter* w, const char* id_name);
BlendRef bw_tpl_id_ref(const BlendWriter* w, const char* id_name);
const BlendStruct* bw_struct(const BlendWriter* w, const char* type_name);
bool bw_has_struct(const BlendWriter* w, const char* type_name);
bool bw_struct_has(const BlendWriter* w, const char* type_name, const char* member);

// --- Blocks ---------------------------------------------------------------------------------------------------------
// A new ID block (code like BLEND_CODE('O','B',0,0)); DATA blocks made after it belong to it (bw_set_group changes it).
BwRef bw_new_id(BlendWriter* w, uint32_t code, const char* type_name);
// New zeroed DATA block of nr structs of a type (in the current group). bw_elem gives the others.
BwRef bw_new(BlendWriter* w, const char* type_name, size_t nr);
// New raw DATA block (sdna 0 unless sdna_type names a struct the template wrote such data as, e.g. "vec3f").
uint64_t bw_raw(BlendWriter* w, const void* data, size_t len, const char* sdna_type);
uint8_t* bw_raw_alloc(BlendWriter* w, size_t len, const char* sdna_type, uint64_t* addr); // zeroed, to fill
uint64_t bw_string(BlendWriter* w, const char* s);                                         // char* member data
// A header block written before the IDs (GLOB, REND) or after them.
BwRef bw_new_header(BlendWriter* w, uint32_t code, const char* type_name, const void* raw, size_t raw_len);
void bw_set_group(BlendWriter* w, BwRef id);
int bw_group(const BlendWriter* w);              // the current group (to restore it with bw_set_group_index)
void bw_set_group_index(BlendWriter* w, int group);
BwRef bw_elem(BwRef r, size_t index);   // the index-th struct of r's block (r must be its first)
BwRef bw_at(BlendWriter* w, uint64_t addr, const char* type_name); // NULL ref when addr is not an output block
BwBlock* bw_block_at(BlendWriter* w, uint64_t addr);

// Clones a template struct instance (and every DATA block of its ID reached through pointers, except members named in
// skip: "Struct.member" or ".member" for any struct, separated by spaces). ID pointers go through map (template ID
// address -> output address; NULL map or a 0 result clears them). The root becomes an ID block when code is not 0.
typedef uint64_t (*BwIdMap)(void* user, uint64_t tpl_id_addr);
BwRef bw_clone(BlendWriter* w, BlendRef src, uint32_t code, const char* skip, BwIdMap map, void* user);
// Clones a whole template ID by name (its block + reached DATA) as a new ID in a new group.
BwRef bw_clone_id(BlendWriter* w, const char* tpl_id_name, const char* skip, BwIdMap map, void* user);

// --- Members (by name; '|' separates alternatives across versions) -------------------------------------------------
bool bw_has(BwRef r, const char* member);
BwRef bw_member(BwRef r, const char* member);           // embedded struct
BwRef bw_member_elem(BwRef r, const char* member, int index); // element of an embedded struct array
bool bw_set_num(BwRef r, const char* member, int index, double v);
static inline bool bw_set_i(BwRef r, const char* member, long long v) { return bw_set_num(r, member, 0, (double)v); }
static inline bool bw_set_f(BwRef r, const char* member, double v) { return bw_set_num(r, member, 0, v); }
bool bw_set_fv(BwRef r, const char* member, const float* v, int n);
bool bw_set_str(BwRef r, const char* member, const char* s);
bool bw_set_ptr(BwRef r, const char* member, int index, uint64_t addr);
bool bw_set_flag(BwRef r, const char* member, long long bit, bool on); // integer member: sets or clears bits
double bw_get_num(BwRef r, const char* member, int index, double def);
uint64_t bw_get_ptr(BwRef r, const char* member, int index);
BwRef bw_deref(BwRef r, const char* member, const char* type_name); // follows a pointer to an output block
void bw_zero(BwRef r, const char* member);             // clears a member (pointers, lists, values)
// ID name: "OB" + name.
void bw_set_id_name(BwRef id, const char* code2, const char* name);

// ListBase member of owner: appends elem (whose first members are next / prev).
void bw_list_append(BwRef owner, const char* listbase, BwRef elem);
void bw_list_clear(BwRef owner, const char* listbase);
// Pointer array data (T** members): a raw block of n addresses.
uint64_t bw_ptr_array(BlendWriter* w, const uint64_t* addrs, size_t n);

// --- Writing --------------------------------------------------------------------------------------------------------
// Header + header blocks + IDs with their reached DATA + the template's DNA1 + ENDB, written to path through a
// temporary file. version: the header's (the template's). Returns false with a message (Portuguese) in err.
bool bw_write_file(BlendWriter* w, const char* path, char* err, size_t err_cap);
// The same into memory (malloc'd), for tests.
uint8_t* bw_write_memory(BlendWriter* w, size_t* size);
