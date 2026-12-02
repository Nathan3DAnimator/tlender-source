// The Spreadsheet's data (plan item M2f, Blender's Spreadsheet editor): the values of one component and domain of a
// geometry as a table — the element index, the position (point domains, instances) and every attribute of that domain —
// read once into plain arrays (the interface only formats cells). ui_spreadsheet.c draws it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Geometry;

#define SHEET_MAX_COLS 64
typedef struct SheetColumn {
    char name[64];
    uint8_t type;   // GeoAttrType
    uint8_t comps;  // values per row (1, 3, 4)
    bool builtin;   // "position"
    float* v;       // rows * comps (integers and booleans as floats)
} SheetColumn;

typedef struct Sheet {
    int comp, domain;
    uint32_t rows;
    int ncols;
    SheetColumn cols[SHEET_MAX_COLS];
} Sheet;

// The table of a component and domain of g (rows = the domain's size); NULL without memory or a domain the component
// doesn't have. Columns: "position" first where it exists, then the attributes in their order (others are not shown).
Sheet* sheet_build(const struct Geometry* g, int comp, int domain);
void sheet_free(Sheet* sh);
// One value of a cell (k < comps).
float sheet_value(const Sheet* sh, int col, uint32_t row, int k);
// A cell as text: floats with 3 decimals, integers, booleans as "true" / "false", vectors and colors as their parts.
void sheet_cell_text(const Sheet* sh, int col, uint32_t row, char* buf, size_t cap);
