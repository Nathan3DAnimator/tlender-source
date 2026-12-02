// The Spreadsheet's data (spreadsheet.h).
#include "spreadsheet.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "geometry.h"

static bool add_column(Sheet* sh, const Geometry* g, const char* name, int type, bool builtin) {
    if (sh->ncols >= SHEET_MAX_COLS) return false;
    int comps = geometry_attr_type_comps(type);
    // read as floats (vectors, colors) or as the type, then widened to floats
    size_t n = (size_t)(sh->rows ? sh->rows : 1);
    float* v = malloc(sizeof(float) * n * (size_t)comps);
    void* raw = malloc(n * (size_t)geometry_attr_type_size(type));
    bool ok = v && raw && geometry_attr_read(g, sh->comp, name, sh->domain, type, raw);
    if (ok) {
        for (uint32_t r = 0; r < sh->rows; r++)
            switch (type) {
            case GEO_ATTR_INT: v[r] = (float)((const int32_t*)raw)[r]; break;
            case GEO_ATTR_BOOL: v[r] = ((const uint8_t*)raw)[r] ? 1.0f : 0.0f; break;
            default: memcpy(v + (size_t)r * comps, (const float*)raw + (size_t)r * comps, sizeof(float) * (size_t)comps); break;
            }
        SheetColumn* c = &sh->cols[sh->ncols++];
        snprintf(c->name, sizeof c->name, "%s", name);
        c->type = (uint8_t)type;
        c->comps = (uint8_t)comps;
        c->builtin = builtin;
        c->v = v;
        v = NULL;
    }
    free(v);
    free(raw);
    return ok;
}

Sheet* sheet_build(const Geometry* g, int comp, int domain) {
    if (!g || !geometry_comp_has_domain(comp, domain)) return NULL;
    Sheet* sh = calloc(1, sizeof *sh);
    if (!sh) return NULL;
    sh->comp = comp;
    sh->domain = domain;
    sh->rows = geometry_domain_size(g, comp, domain);
    if ((domain == GEO_DOMAIN_POINT && geometry_has(g, comp)) || domain == GEO_DOMAIN_INSTANCE) add_column(sh, g, "position", GEO_ATTR_VEC3, true);
    const GeoAttrs* a = &g->attrs[comp];
    for (int i = 0; i < a->count; i++) {
        const GeoAttr* at = &a->items[i];
        if (at->domain != domain || at->name[0] == '.' || geometry_attr_find(g, comp, at->name) != at) continue; // '.': hidden
        add_column(sh, g, at->name, at->type, false);
    }
    return sh;
}

void sheet_free(Sheet* sh) {
    if (!sh) return;
    for (int i = 0; i < sh->ncols; i++) free(sh->cols[i].v);
    free(sh);
}

float sheet_value(const Sheet* sh, int col, uint32_t row, int k) {
    if (!sh || col < 0 || col >= sh->ncols || row >= sh->rows || k < 0 || k >= sh->cols[col].comps) return 0.0f;
    return sh->cols[col].v[(size_t)row * sh->cols[col].comps + (size_t)k];
}

void sheet_cell_text(const Sheet* sh, int col, uint32_t row, char* buf, size_t cap) {
    if (!cap) return;
    buf[0] = 0;
    if (!sh || col < 0 || col >= sh->ncols || row >= sh->rows) return;
    const SheetColumn* c = &sh->cols[col];
    const float* v = c->v + (size_t)row * c->comps;
    switch (c->type) {
    case GEO_ATTR_INT: snprintf(buf, cap, "%d", (int)v[0]); break;
    case GEO_ATTR_BOOL: snprintf(buf, cap, "%s", v[0] != 0.0f ? "true" : "false"); break;
    case GEO_ATTR_VEC3: snprintf(buf, cap, "%.3f  %.3f  %.3f", v[0], v[1], v[2]); break;
    case GEO_ATTR_COLOR: snprintf(buf, cap, "%.3f  %.3f  %.3f  %.3f", v[0], v[1], v[2], v[3]); break;
    default: snprintf(buf, cap, "%.3f", v[0]); break;
    }
}
