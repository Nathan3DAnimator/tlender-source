// The Wrangle node's expression (plan item P2): a small per-element language compiled to a register program that runs
// over blocks of elements (each instruction over a whole block, the blocks over the thread pool).
//
//   @P.z += noise(@P * 4) - 0.5;          statements separated by ';' (or a line break)
//   h = length(@P); @altura = h * A;      locals (no '@'), attributes ('@name'), the node's inputs A, B (numbers) and V
//   @Cd = h > 1 ? vec(1, 0, 0) : V;       (a vector); vec(x, y, z), .x .y .z (.r .g .b) and the ternary
//
// Values are numbers or vectors (3 components); a number used with a vector is repeated on the three. Comparisons and
// && || ! give 1 or 0. '@P' is the position, '@N' the normal (read only), '@index' the element's number, '@count' how many
// there are; any other '@name' is an attribute of the geometry (a number or a vector by its type; a new one by what is
// assigned to it first). Functions: sin cos tan asin acos atan atan2 sqrt abs sign floor ceil fract exp log pow min max
// clamp mix length normalize dot cross distance noise (Blender's Noise Texture, Fac, scale 1) vnoise (its Color as a
// vector) rand (a hash of a number or vector in [0, 1)); constant PI.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define WRANGLE_MAX_SLOTS 32
#define WRANGLE_NAME_LEN 64

// What a program reads and writes, besides its locals: the attributes (and P, N), and the inputs A, B, V ("#A"...).
typedef struct WrangleSlot {
    char name[WRANGLE_NAME_LEN]; // "P", "N", an attribute's name, "#A", "#B", "#V"
    int width;                   // 1 or 3
    bool read, write;
    bool exists;                 // the caller has values for it (otherwise a written-only new attribute)
} WrangleSlot;

typedef struct WrangleProg WrangleProg;

// The width of an attribute the geometry already has (1 a number, 3 a vector), 0 when it has none. P and N are asked
// as "P" and "N".
typedef int (*WrangleWidthFn)(void* user, const char* name);

// Compiles src; NULL with a message (translated, with the position) in err.
WrangleProg* wrangle_compile(const char* src, WrangleWidthFn width, void* user, char* err, int err_cap);
void wrangle_free(WrangleProg* p);
int wrangle_slot_count(const WrangleProg* p);
const WrangleSlot* wrangle_slot(const WrangleProg* p, int i);
int wrangle_instruction_count(const WrangleProg* p);

// Runs the program on n elements. data[i] holds slot i's values, 4 floats per element (the number in the first): the
// read slots come filled, the written ones get the results (filled with the old values first when they exist: an
// element whose sel (4 floats per element, NULL: all) is not > 0 keeps them). False without memory.
bool wrangle_run(const WrangleProg* p, float* const* data, const float* sel, uint32_t n);
