// Low-level reader for Blender's .blend files: header, file blocks (BHead), the SDNA catalog and
// pointer remapping by old address. Structs are read by member NAME through the file's own SDNA,
// so the reader does not depend on the layout of any particular Blender version.
//
// Supported: legacy 12-byte headers (32/64-bit pointers, little/big endian) and the 17-byte header of
// Blender 5.x (64-bit "large" block headers), uncompressed, zstd-compressed (3.0+) or gzip-compressed (2.8x-2.9x) files.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLEND_CODE(a, b, c, d) ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) | ((uint32_t)(uint8_t)(c) << 16) | ((uint32_t)(uint8_t)(d) << 24))

typedef struct BlendField {
    const char* name;  // bare member name: "loc" for "loc[3]", "next" for "*next", "func" for "(*func)()"
    const char* decl;  // name as declared in the SDNA
    int type;          // SDNA type index
    int offset;        // bytes from the start of the struct
    int size;          // total bytes
    int elem_size;     // bytes of one element (the pointer size for pointers)
    int count;         // number of elements (product of the array dimensions, 1 for scalars)
    int ptr_level;     // 0 = value, 1 = "*x", 2 = "**x"
    bool func;         // function pointer
} BlendField;

typedef struct BlendStruct {
    int type;          // SDNA type index of the struct
    const char* name;  // type name ("Object", "Mesh", ...)
    int size;
    int field_count;
    BlendField* fields;
} BlendStruct;

typedef struct BlendBlock {
    uint32_t code;     // BLEND_CODE('O','B',0,0), BLEND_CODE('D','A','T','A'), ...
    int sdna;          // struct index in the SDNA
    uint64_t old;      // address the data had when the file was written
    size_t len;        // bytes of data
    size_t nr;         // number of structs in the block
    const uint8_t* data;
} BlendBlock;

typedef struct BlendFile {
    uint8_t* buf;      // whole (decompressed) file
    size_t size;
    int ptr_size;      // 4 or 8
    bool big_endian;
    int version;       // e.g. 503 for Blender 5.3
    int subversion;    // FileGlobal.subversion (0 when there is no GLOB block)
    bool compressed;   // the file on disk was zstd-compressed

    BlendBlock* blocks;
    int block_count;

    // SDNA
    char** names;
    int name_count;
    char** types;
    int16_t* type_sizes;
    int type_count;
    BlendStruct* structs;
    int struct_count;
    int* struct_of_type; // type index -> struct index, or -1 for basic types

    // Blocks sorted by old address (indices into blocks)
    int* by_addr;
    // ID block (index) each block belongs to: data blocks follow their ID; -1 before the first one
    int* group;
} BlendFile;

// Opens and parses a file. On failure returns false with a translated message in err.
bool blend_open(BlendFile* f, const char* path, char* err, size_t err_cap);
// Same from memory; the data is copied (and decompressed when needed).
bool blend_open_memory(BlendFile* f, const void* data, size_t size, char* err, size_t err_cap);
void blend_close(BlendFile* f);

const BlendStruct* blend_struct_by_name(const BlendFile* f, const char* type_name);
const BlendStruct* blend_block_struct(const BlendFile* f, const BlendBlock* b);
const char* blend_type_name(const BlendFile* f, int type);
// Looks up a member by bare name. `name` may list alternatives separated by '|' ("scale|size"),
// which covers members renamed across Blender versions.
const BlendField* blend_field(const BlendFile* f, const BlendStruct* st, const char* name);
// Block whose data contains the old address (NULL if none); *offset receives the offset inside it.
const BlendBlock* blend_block_at(const BlendFile* f, uint64_t old, size_t* offset);

// A view of one struct instance in the file.
typedef struct BlendRef {
    const BlendFile* f;
    const BlendStruct* st;
    const uint8_t* p;
    const BlendBlock* block; // block holding the instance (NULL for unknown)
    uint32_t step;           // blend_list_next: elements walked (a damaged file can link a list back into itself)
} BlendRef;

static inline bool blend_ok(BlendRef r) { return r.p != NULL && r.st != NULL; }
static inline BlendRef blend_null(void) { BlendRef r = { 0 }; return r; }

// The index-th struct of a block (typed by the block's SDNA index).
BlendRef blend_ref_block(const BlendFile* f, const BlendBlock* b, size_t index);
// Reinterprets an address as the given struct type (NULL ref if the address is unknown).
BlendRef blend_ref_addr(const BlendFile* f, uint64_t old, const char* type_name);
// The same, resolving the address as a pointer stored in ctx (data addresses are only unique inside an ID).
BlendRef blend_ref_addr_in(BlendRef ctx, uint64_t old, const char* type_name);
bool blend_is(BlendRef r, const char* type_name);
bool blend_has(BlendRef r, const char* member);

// Embedded struct member ("id", "r", "master_collection" when not a pointer).
BlendRef blend_member(BlendRef r, const char* member);
// Follows a pointer member. The result is typed by the member's struct type, or by the target block's SDNA
// for untyped (void) pointers.
BlendRef blend_deref(BlendRef r, const char* member);
// Follows a pointer member to the index-th struct of the array it points to ("dna_attributes", "layers").
BlendRef blend_deref_index(BlendRef r, const char* member, size_t index);
// Follows a pointer stored at element `index` of a pointer array member ("mat" in Object: Material**).
BlendRef blend_deref_array(BlendRef r, const char* member, int index);

// Numeric element `index` of a member, converted from its stored type (char, short, int, float, double, ...).
double blend_num(BlendRef r, const char* member, int index, double def);
static inline int blend_int(BlendRef r, const char* member, int def) { return (int)blend_num(r, member, 0, def); }
static inline float blend_float(BlendRef r, const char* member, float def) { return (float)blend_num(r, member, 0, def); }
// Reads up to n numeric elements into out; returns how many the member had (0 when missing).
int blend_floats(BlendRef r, const char* member, float* out, int n);
// Old address held by a pointer member (element `index` for pointer arrays); 0 when missing or null.
uint64_t blend_ptr(BlendRef r, const char* member, int index);
// The index-th address of a T** member (a pointer to an array of pointers), as stored; 0 when out of range.
uint64_t blend_ptr_array_elem(BlendRef r, const char* member, int index);
// Copies a char array member into out (always terminated). Returns out.
const char* blend_str(BlendRef r, const char* member, char* out, size_t cap);
// Raw bytes pointed to by a pointer member, with the byte length available from the address to the block end.
const uint8_t* blend_ptr_data(BlendRef r, const char* member, size_t* avail);
// Raw bytes at an old address.
const uint8_t* blend_addr_data(const BlendFile* f, uint64_t old, size_t* avail);
const uint8_t* blend_addr_data_in(BlendRef ctx, uint64_t old, size_t* avail);

// ListBase traversal: for (BlendRef it = blend_list_first(r, "objects"); blend_ok(it); it = blend_list_next(it))
BlendRef blend_list_first(BlendRef r, const char* listbase_member);
BlendRef blend_list_next(BlendRef it);

// Reads integers/floats/pointers stored in the file's byte order.
uint64_t blend_read_ptr(const BlendFile* f, const uint8_t* p);
int32_t blend_read_i32(const BlendFile* f, const uint8_t* p);
float blend_read_f32(const BlendFile* f, const uint8_t* p);
