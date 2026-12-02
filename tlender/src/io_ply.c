// Stanford PLY (.ply) import and export, like Blender's C++ PLY importer/exporter (io/ply). Import: ASCII and binary
// little/big endian, any scalar or list type; vertex x/y/z, nx/ny/nz (smooth shading), UVs (s/t, u/v, texture_u/v,
// texture_s/t, or a per-face "texcoord" list), colors (reported: Tlender keeps no vertex colors), faces from
// "vertex_indices"/"vertex_index" (faces with repeated or invalid vertices dropped, as Blender does), "edge" elements
// (reported). Optional Merge by Distance. Export: one mesh with every written object in world space (file axes and
// scale), vertices split where UVs or normals differ, binary little endian (default) or ASCII.
#include "io_obj_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh_attr.h"
#include "tasks.h"
#include "platform.h"

typedef enum PlyType { PT_NONE, PT_I8, PT_U8, PT_I16, PT_U16, PT_I32, PT_U32, PT_F32, PT_F64 } PlyType;
static const int k_type_size[] = { 0, 1, 1, 2, 2, 4, 4, 4, 8 };

typedef struct PlyProp {
    char name[64];
    int type;       // PlyType of the value (list items)
    int count_type; // lists: PlyType of the count, else PT_NONE
} PlyProp;

typedef struct PlyElem {
    char name[64];
    uint64_t count;
    PlyProp props[64];
    int nprops;
} PlyElem;

typedef enum PlyFormat { PLY_ASCII, PLY_LE, PLY_BE } PlyFormat;

static int ply_type(const char* s, int n) {
    static const struct { const char* name; int type; } t[] = {
        { "char", PT_I8 },   { "int8", PT_I8 },     { "uchar", PT_U8 },   { "uint8", PT_U8 },     { "short", PT_I16 },
        { "int16", PT_I16 }, { "ushort", PT_U16 },  { "uint16", PT_U16 }, { "int", PT_I32 },      { "int32", PT_I32 },
        { "uint", PT_U32 },  { "uint32", PT_U32 },  { "float", PT_F32 },  { "float32", PT_F32 }, { "double", PT_F64 },
        { "float64", PT_F64 },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if ((int)strlen(t[i].name) == n && memcmp(t[i].name, s, (size_t)n) == 0) return t[i].type;
    return PT_NONE;
}

static const char* word(const char* p, const char** w, int* n) {
    p = iom_skip_space(p);
    *w = p;
    while (*p && !iom_is_space(*p) && *p != '\n') p++;
    *n = (int)(p - *w);
    return p;
}

// The header: format, elements; *body the first byte after "end_header\n". False when it is not a PLY.
static bool ply_header(const IomFile* f, int* format, PlyElem* elems, int* nelems, const char** body) {
    const char* p = f->data;
    const char* end = f->data + f->size;
    if (f->size < 4 || strncmp(p, "ply", 3) != 0 || (p[3] != '\n' && p[3] != '\r')) return false;
    *nelems = 0;
    *format = -1;
    PlyElem* cur = NULL;
    p = iom_next_line(p, end);
    while (p < end) {
        const char* w;
        int n;
        const char* a = word(p, &w, &n);
        const char* next = iom_next_line(p, end);
        if (n == 10 && memcmp(w, "end_header", 10) == 0) {
            *body = next;
            return *format >= 0;
        }
        if (n == 6 && memcmp(w, "format", 6) == 0) {
            const char* v;
            int vn;
            word(a, &v, &vn);
            if (vn == 5 && memcmp(v, "ascii", 5) == 0) *format = PLY_ASCII;
            else if (vn == 20 && memcmp(v, "binary_little_endian", 20) == 0) *format = PLY_LE;
            else if (vn == 17 && memcmp(v, "binary_big_endian", 17) == 0) *format = PLY_BE;
            else return false;
        } else if (n == 7 && memcmp(w, "element", 7) == 0) {
            if (*nelems >= 16) return false;
            cur = &elems[(*nelems)++];
            memset(cur, 0, sizeof *cur);
            const char* v;
            int vn;
            a = word(a, &v, &vn);
            snprintf(cur->name, sizeof cur->name, "%.*s", vn, v);
            int64_t c;
            if (!iom_parse_int(a, &c) || c < 0) return false;
            cur->count = (uint64_t)c;
        } else if (n == 8 && memcmp(w, "property", 8) == 0) {
            if (!cur || cur->nprops >= 64) return false;
            PlyProp* pr = &cur->props[cur->nprops++];
            memset(pr, 0, sizeof *pr);
            const char* v;
            int vn;
            a = word(a, &v, &vn);
            if (vn == 4 && memcmp(v, "list", 4) == 0) {
                a = word(a, &v, &vn);
                pr->count_type = ply_type(v, vn);
                a = word(a, &v, &vn);
                pr->type = ply_type(v, vn);
                if (!pr->count_type || !pr->type) return false;
            } else {
                pr->type = ply_type(v, vn);
                if (!pr->type) return false;
            }
            word(a, &v, &vn);
            snprintf(pr->name, sizeof pr->name, "%.*s", vn, v);
        }
        p = next;
    }
    return false;
}

static inline double rd(const uint8_t* p, int type, bool be) {
    uint8_t b[8];
    int n = k_type_size[type];
    if (be)
        for (int i = 0; i < n; i++) b[i] = p[n - 1 - i];
    else
        memcpy(b, p, (size_t)n);
    switch (type) {
    case PT_I8: return (int8_t)b[0];
    case PT_U8: return b[0];
    case PT_I16: { int16_t v; memcpy(&v, b, 2); return v; }
    case PT_U16: { uint16_t v; memcpy(&v, b, 2); return v; }
    case PT_I32: { int32_t v; memcpy(&v, b, 4); return v; }
    case PT_U32: { uint32_t v; memcpy(&v, b, 4); return v; }
    case PT_F32: { float v; memcpy(&v, b, 4); return v; }
    case PT_F64: { double v; memcpy(&v, b, 8); return v; }
    default: return 0;
    }
}

static int find_prop(const PlyElem* e, const char* const* names) {
    for (int k = 0; names[k]; k++)
        for (int i = 0; i < e->nprops; i++)
            if (!e->props[i].count_type && strcmp(e->props[i].name, names[k]) == 0) return i;
    return -1;
}

// Reads every element; the vertex columns we use go to `cols` (per vertex: cols[c][v]).
// The Gaussian splats of 3DGS files (sugestão #73): the base color (spherical harmonics of order 0), the opacity (a
// logit), the scales (logs) and the rotation (a quaternion w x y z)
enum { C_X, C_Y, C_Z, C_NX, C_NY, C_NZ, C_U, C_V, C_DC0, C_DC1, C_DC2, C_OP, C_S0, C_S1, C_S2, C_R0, C_R1, C_R2, C_R3, C_COUNT };

typedef struct PlyRead {
    const PlyElem* ve;  // vertex element
    int col_prop[C_COUNT];
    float* cols[C_COUNT];
    uint64_t nv;
    // Faces
    uint32_t nf;
    uint32_t* fstart; // [nf + 1]
    uint32_t* idx;    // corners (vertex indices; UINT32_MAX invalid)
    float (*fuv)[2];  // per corner from "texcoord" (or NULL)
    uint32_t edges;
    bool colors;
    // Binary vertex decode
    const uint8_t* vdata;
    size_t vstride;
    size_t prop_off[64];
    bool be;
} PlyRead;

static void decode_vertices(void* arg, int k) {
    PlyRead* r = arg;
    uint64_t lo = r->nv * (uint64_t)k / 64, hi = r->nv * (uint64_t)(k + 1) / 64;
    for (uint64_t v = lo; v < hi; v++) {
        const uint8_t* p = r->vdata + v * r->vstride;
        for (int c = 0; c < C_COUNT; c++) {
            int pi = r->col_prop[c];
            if (pi >= 0) r->cols[c][v] = (float)rd(p + r->prop_off[pi], r->ve->props[pi].type, r->be);
        }
    }
}

static bool grow_u32(uint32_t** a, uint64_t* cap, uint64_t need) {
    if (need <= *cap) return true;
    uint64_t c = *cap ? *cap : 1024;
    while (c < need) c *= 2;
    if (c > UINT32_MAX) return false;
    uint32_t* n = realloc(*a, sizeof **a * c);
    if (!n) return false;
    *a = n;
    *cap = c;
    return true;
}

// A face's corners (count already read) into the arrays; vals: the values as doubles.
static bool push_face(PlyRead* r, uint64_t* icap, uint64_t* fcap, const double* vals, uint32_t n, const double* uvs,
                      uint32_t nuv) {
    uint32_t base = r->nf ? r->fstart[r->nf] : 0;
    if (!grow_u32(&r->idx, icap, (uint64_t)base + n + 1)) return false;
    if (!grow_u32(&r->fstart, fcap, (uint64_t)r->nf + 2)) return false;
    if (r->nf == 0) r->fstart[0] = 0;
    for (uint32_t i = 0; i < n; i++) {
        double v = vals[i];
        r->idx[base + i] = v >= 0 && v < (double)r->nv ? (uint32_t)v : UINT32_MAX;
    }
    if (uvs) {
        float(*nu)[2] = realloc(r->fuv, sizeof *nu * (size_t)(*icap));
        if (!nu) return false;
        r->fuv = nu;
        for (uint32_t i = 0; i < n; i++) {
            r->fuv[base + i][0] = 2 * i + 1 < nuv ? (float)uvs[2 * i] : 0.0f;
            r->fuv[base + i][1] = 2 * i + 1 < nuv ? (float)uvs[2 * i + 1] : 0.0f;
        }
    }
    r->fstart[++r->nf] = base + n;
    return true;
}

static bool ply_read_body(const IomFile* f, int format, const PlyElem* elems, int nelems, const char* body, PlyRead* r,
                          char* err, size_t err_cap) {
    const char* end = f->data + f->size;
    const uint8_t* bp = (const uint8_t*)body;
    const uint8_t* bend = (const uint8_t*)end;
    const char* tp = body;
    bool be = format == PLY_BE;
    uint64_t icap = 0, fcap = 0;
    double* vals = malloc(sizeof *vals * 65536);
    double* uvs = malloc(sizeof *uvs * 65536);
    if (!vals || !uvs) {
        free(vals);
        free(uvs);
        return false;
    }
    bool ok = true, truncated = false;
    for (int ei = 0; ei < nelems && ok; ei++) {
        const PlyElem* e = &elems[ei];
        bool is_vertex = e == r->ve, is_face = strcmp(e->name, "face") == 0, is_edge = strcmp(e->name, "edge") == 0;
        int face_list = -1, tex_list = -1;
        if (is_face) {
            for (int i = 0; i < e->nprops; i++)
                if (e->props[i].count_type && (strcmp(e->props[i].name, "vertex_indices") == 0 || strcmp(e->props[i].name, "vertex_index") == 0))
                    face_list = i;
            for (int i = 0; i < e->nprops && face_list < 0; i++)
                if (e->props[i].count_type) face_list = i;
            for (int i = 0; i < e->nprops; i++)
                if (e->props[i].count_type && strcmp(e->props[i].name, "texcoord") == 0) tex_list = i;
        }
        if (is_edge) r->edges += (uint32_t)e->count;
        bool scalar = true;
        size_t stride = 0;
        for (int i = 0; i < e->nprops; i++) {
            scalar &= !e->props[i].count_type;
            stride += (size_t)k_type_size[e->props[i].type];
        }
        if (format != PLY_ASCII && scalar) { // fixed records
            if ((uint64_t)(bend - bp) / (stride ? stride : 1) < e->count) {
                truncated = true;
                ok = false;
                break;
            }
            if (is_vertex) {
                r->vdata = bp;
                r->vstride = stride;
                r->be = be;
                size_t off = 0;
                for (int i = 0; i < e->nprops; i++) {
                    r->prop_off[i] = off;
                    off += (size_t)k_type_size[e->props[i].type];
                }
                tl_parallel_for(64, decode_vertices, r);
            }
            bp += stride * e->count;
            continue;
        }
        for (uint64_t k = 0; k < e->count && ok; k++) {
            uint32_t nidx = 0, nuv = 0;
            for (int i = 0; i < e->nprops; i++) {
                const PlyProp* pr = &e->props[i];
                uint64_t cnt = 1;
                if (pr->count_type) {
                    double c = 0;
                    if (format == PLY_ASCII) {
                        const char* q = iom_parse_double(tp, &c);
                        while (!q && *tp) { // line breaks between values
                            tp = iom_skip_space(tp);
                            if (*tp == '\n') tp++;
                            else break;
                            q = iom_parse_double(tp, &c);
                        }
                        if (!q) {
                            truncated = true;
                            ok = false;
                            break;
                        }
                        tp = q;
                    } else {
                        if (bp + k_type_size[pr->count_type] > bend) {
                            truncated = true;
                            ok = false;
                            break;
                        }
                        c = rd(bp, pr->count_type, be);
                        bp += k_type_size[pr->count_type];
                    }
                    cnt = c > 0 && c < 65536 ? (uint64_t)c : 0;
                }
                for (uint64_t j = 0; j < cnt; j++) {
                    double v = 0;
                    if (format == PLY_ASCII) {
                        const char* q = iom_parse_double(tp, &v);
                        while (!q && *tp) {
                            tp = iom_skip_space(tp);
                            if (*tp == '\n') tp++;
                            else break;
                            q = iom_parse_double(tp, &v);
                        }
                        if (!q) {
                            truncated = true;
                            ok = false;
                            break;
                        }
                        tp = q;
                    } else {
                        if (bp + k_type_size[pr->type] > bend) {
                            truncated = true;
                            ok = false;
                            break;
                        }
                        v = rd(bp, pr->type, be);
                        bp += k_type_size[pr->type];
                    }
                    if (is_face && i == face_list) vals[nidx++] = v;
                    else if (is_face && i == tex_list) uvs[nuv++] = v;
                    else if (is_vertex && !pr->count_type)
                        for (int c = 0; c < C_COUNT; c++)
                            if (r->col_prop[c] == i) r->cols[c][k] = (float)v;
                }
                if (!ok) break;
            }
            if (ok && is_face) ok = push_face(r, &icap, &fcap, vals, nidx, tex_list >= 0 ? uvs : NULL, nuv);
        }
        if (format == PLY_ASCII) {
            tp = iom_skip_space(tp);
            if (*tp == '\n') tp++;
        }
    }
    free(vals);
    free(uvs);
    if (truncated) {
        // What was read stays (the faces before the end): like a damaged file in Blender, the rest is lost
        if (!r->ve || !r->nv) {
            if (err && err_cap) snprintf(err, err_cap, "%s", TR("Arquivo PLY truncado."));
            return false;
        }
        return true;
    }
    return ok;
}

// A 3DGS file's splats as the points' attributes (sugestão #73): splat_color (rgb from the order 0 harmonics, alpha the
// opacity's sigmoid), splat_scale (the scales' exp) and splat_rot (the rotation normalized, w x y z); the object shows
// them as splats.
static void splats_from_columns(Scene* s, int o, const PlyRead* r, const uint32_t* first, uint32_t kept) {
    Mesh* m = &s->meshes[s->objects[o].mesh];
    float* col = mesh_attr_ensure(m, "splat_color", MESH_ATTR_POINT, 4, true);
    float* scl = mesh_attr_ensure(m, "splat_scale", MESH_ATTR_POINT, 3, false);
    float* rot = mesh_attr_ensure(m, "splat_rot", MESH_ATTR_POINT, 4, false);
    if (!col || !scl || !rot) return;
    const float sh0 = 0.28209479177387814f; // the order 0 spherical harmonic
    for (uint32_t v = 0; v < kept && v < m->vert_count; v++) {
        uint32_t k = first ? first[v] : v;
        for (int c = 0; c < 3; c++) {
            float x = 0.5f + sh0 * r->cols[C_DC0 + c][k];
            col[v * 4 + c] = x < 0.0f ? 0.0f : x;
            scl[v * 3 + c] = expf(r->cols[C_S0 + c][k]);
        }
        col[v * 4 + 3] = 1.0f / (1.0f + expf(-r->cols[C_OP][k]));
        float q[4] = { r->cols[C_R0][k], r->cols[C_R1][k], r->cols[C_R2][k], r->cols[C_R3][k] };
        float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        for (int c = 0; c < 4; c++) rot[v * 4 + c] = l > 0.0f ? q[c] / l : (c == 0 ? 1.0f : 0.0f);
    }
    mesh_attr_changed(m, "splat_color");
    mesh_attr_changed(m, "splat_scale");
    mesh_attr_changed(m, "splat_rot");
    s->objects[o].show_splats = true;
    s->objects[o].splat_scale = 1.0f;
}

static void ply_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    imp->merge_vertices = false; // Blender's PLY defaults: Y forward, Z up (Tlender's), no merge
    exp->apply_deform = true;
    exp->normals = false;
    exp->variant = 0;
}

bool ply_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IomFile f;
    if (!iom_read_file(path, &f)) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível abrir %s."), path);
        return false;
    }
    int format = -1, nelems = 0;
    PlyElem* elems = calloc(16, sizeof *elems);
    const char* body = NULL;
    if (!elems || !ply_header(&f, &format, elems, &nelems, &body)) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não é um arquivo PLY válido."));
        free(elems);
        iom_file_free(&f);
        return false;
    }
    PlyRead r;
    memset(&r, 0, sizeof r);
    for (int i = 0; i < nelems; i++)
        if (strcmp(elems[i].name, "vertex") == 0) r.ve = &elems[i];
    bool ok = true;
    char unknown[256] = "";
    if (r.ve) {
        static const char* const nx[] = { "x", NULL }, *const ny[] = { "y", NULL }, *const nz[] = { "z", NULL };
        static const char* const nnx[] = { "nx", NULL }, *const nny[] = { "ny", NULL }, *const nnz[] = { "nz", NULL };
        static const char* const nu[] = { "s", "u", "texture_u", "texture_s", NULL };
        static const char* const nv[] = { "t", "v", "texture_v", "texture_t", NULL };
        static const char* const dc0[] = { "f_dc_0", NULL }, *const dc1[] = { "f_dc_1", NULL }, *const dc2[] = { "f_dc_2", NULL };
        static const char* const op[] = { "opacity", NULL }, *const s0[] = { "scale_0", NULL }, *const s1[] = { "scale_1", NULL };
        static const char* const s2[] = { "scale_2", NULL }, *const r0[] = { "rot_0", NULL }, *const r1[] = { "rot_1", NULL };
        static const char* const r2[] = { "rot_2", NULL }, *const r3[] = { "rot_3", NULL };
        const char* const* names[C_COUNT] = { nx, ny, nz, nnx, nny, nnz, nu, nv, dc0, dc1, dc2, op, s0, s1, s2, r0, r1, r2, r3 };
        for (int c = 0; c < C_COUNT; c++) r.col_prop[c] = find_prop(r.ve, names[c]);
        for (int c = C_DC0; c < C_COUNT; c++) // a splat file has them all, else none is read
            if (r.col_prop[c] < 0) {
                for (int k = C_DC0; k < C_COUNT; k++) r.col_prop[k] = -1;
                break;
            }
        if (r.col_prop[C_U] >= 0 && r.col_prop[C_V] < 0) r.col_prop[C_U] = -1;
        if (r.col_prop[C_NX] < 0 || r.col_prop[C_NY] < 0 || r.col_prop[C_NZ] < 0) r.col_prop[C_NX] = r.col_prop[C_NY] = r.col_prop[C_NZ] = -1;
        r.nv = r.ve->count;
        if (r.nv >= UINT32_MAX || r.col_prop[C_X] < 0 || r.col_prop[C_Y] < 0 || r.col_prop[C_Z] < 0) ok = false;
        for (int c = 0; ok && c < C_COUNT; c++)
            if (r.col_prop[c] >= 0) {
                r.cols[c] = calloc(r.nv ? r.nv : 1, sizeof(float));
                ok = r.cols[c] != NULL;
            }
        for (int i = 0; ok && i < r.ve->nprops; i++) {
            const char* n = r.ve->props[i].name;
            bool used = false;
            for (int c = 0; c < C_COUNT; c++) used |= r.col_prop[c] == i;
            if (used) continue;
            if (strstr(n, "red") || strstr(n, "green") || strstr(n, "blue") || strstr(n, "alpha")) {
                r.colors = true;
                continue;
            }
            if (r.col_prop[C_OP] >= 0 && strncmp(n, "f_rest_", 7) == 0) continue; // the splats' view-dependent color
            if (r.col_prop[C_OP] >= 0 && (!strcmp(n, "nx") || !strcmp(n, "ny") || !strcmp(n, "nz"))) continue;
            size_t l = strlen(unknown);
            if (l + strlen(n) + 3 < sizeof unknown) snprintf(unknown + l, sizeof unknown - l, "%s%s", l ? ", " : "", n);
        }
    } else {
        ok = false;
    }
    if (!ok) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("O PLY não tem vértices com x, y e z."));
    } else {
        ok = ply_read_body(&f, format, elems, nelems, body, &r, err, err_cap);
        if (!ok && err && err_cap && !err[0]) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    }
    iom_file_free(&f);
    uint32_t nv = (uint32_t)r.nv;
    // Merge by Distance (Blender's 0.0001)
    uint32_t* remap = NULL;
    float(*pos)[3] = NULL;
    uint32_t kept = nv;
    if (ok) {
        pos = malloc(sizeof *pos * (nv ? nv : 1));
        ok = pos != NULL;
        for (uint32_t v = 0; ok && v < nv; v++) {
            pos[v][0] = r.cols[C_X][v];
            pos[v][1] = r.cols[C_Y][v];
            pos[v][2] = r.cols[C_Z][v];
        }
    }
    uint32_t* first = NULL;
    if (ok && opt->merge_vertices && nv) {
        remap = malloc(sizeof *remap * nv);
        first = malloc(sizeof *first * nv);
        ok = remap && first;
        if (ok) {
            kept = iom_weld_distance((const float(*)[3])pos, nv, 0.0001f, remap, first);
            ok = kept != UINT32_MAX;
        }
    }
    // Faces: valid ones (>= 3 distinct, existing vertices)
    uint32_t faces = 0, loops = 0, dropped = 0;
    uint8_t* keep = NULL;
    if (ok) {
        keep = malloc(r.nf ? r.nf : 1);
        ok = keep != NULL;
        for (uint32_t fi = 0; ok && fi < r.nf; fi++) {
            uint32_t a = r.fstart[fi], n = r.fstart[fi + 1] - a;
            bool good = n >= 3;
            for (uint32_t i = 0; i < n && good; i++) {
                uint32_t v = r.idx[a + i];
                if (v == UINT32_MAX) good = false;
                else if (remap) r.idx[a + i] = remap[v];
            }
            for (uint32_t i = 1; i < n && good; i++)
                for (uint32_t j = 0; j < i && good; j++) good = r.idx[a + i] != r.idx[a + j];
            keep[fi] = good;
            if (good) {
                faces++;
                loops += n;
            } else {
                dropped++;
            }
        }
    }
    Scene tmp;
    scene_init_empty(&tmp);
    Mesh m;
    task_step(0.5f); // read
    if (ok) ok = iom_mesh_alloc(&m, kept, faces, loops);
    if (ok) {
        for (uint32_t v = 0; v < kept; v++) {
            uint32_t src = first ? first[v] : v;
            m.co[v] = v3(pos[src][0], pos[src][1], pos[src][2]);
        }
        uint32_t of = 0, ol = 0;
        bool uvs = r.col_prop[C_U] >= 0 || r.fuv;
        bool normals = r.col_prop[C_NX] >= 0;
        for (uint32_t fi = 0; fi < r.nf; fi++) {
            if (!keep[fi]) continue;
            uint32_t a = r.fstart[fi], n = r.fstart[fi + 1] - a;
            m.face_start[of] = ol;
            m.face_size[of] = n;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t v = r.idx[a + i];
                m.loops[ol + i] = v;
                if (r.fuv) {
                    m.uv[ol + i][0] = r.fuv[a + i][0];
                    m.uv[ol + i][1] = r.fuv[a + i][1];
                } else if (uvs) {
                    uint32_t src = first ? first[v] : v;
                    m.uv[ol + i][0] = r.cols[C_U][src];
                    m.uv[ol + i][1] = r.cols[C_V][src];
                }
            }
            if (normals) { // the face looks smooth when its vertex normals differ from its own
                vec3 fn = v3(0, 0, 0);
                for (uint32_t i = 0; i < n; i++) {
                    vec3 c = m.co[m.loops[ol + i]], d = m.co[m.loops[ol + (i + 1) % n]];
                    fn.x += (c.y - d.y) * (c.z + d.z);
                    fn.y += (c.z - d.z) * (c.x + d.x);
                    fn.z += (c.x - d.x) * (c.y + d.y);
                }
                fn = v3_norm(fn);
                bool differs = false;
                for (uint32_t i = 0; i < n && !differs; i++) {
                    uint32_t v = first ? first[m.loops[ol + i]] : m.loops[ol + i];
                    vec3 vn = v3(r.cols[C_NX][v], r.cols[C_NY][v], r.cols[C_NZ][v]);
                    float len = v3_len(vn);
                    if (len > 0.0f) differs = v3_dot(vn, fn) / len < 0.99995f;
                }
                if (differs && opt->smooth_from_normals) m.fflag[of] = MESH_FACE_SMOOTH;
            }
            of++;
            ol += n;
        }
        task_step(0.7f);
        mesh_rebuild(&m);
        char stem[TL_NAME_LEN];
        iom_file_stem(path, stem, sizeof stem);
        int o = iom_add_mesh_object(&tmp, stem, &m, opt);
        ok = o >= 0;
        if (ok && r.col_prop[C_OP] >= 0) splats_from_columns(&tmp, o, &r, first, kept);
    }
    if (ok) {
        if (dropped) io_report_warn(rep, TR("%u faces inválidas (vértices repetidos ou fora do arquivo) ignoradas"), dropped);
        if (r.edges) io_report_warn(rep, TR("%u arestas soltas ignoradas: o Tlender não guarda arestas sem face"), r.edges);
        if (r.colors) io_report_warn(rep, TR("Cores por vértice ignoradas: o Tlender não guarda cores de vértice"));
        if (unknown[0]) io_report_warn(rep, TR("Propriedades de vértice ignoradas: %s"), unknown);
        if (r.col_prop[C_OP] >= 0)
            io_report_warn(rep, TR("%u Gaussian splats: a cor que muda com o ângulo de vista (harmônicos de ordem maior) fica de fora"), kept);
        if (remap && kept < nv) io_report_warn(rep, TR("%u vértices juntados"), nv - kept);
    } else if (err && err_cap && !err[0]) {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    }
    for (int c = 0; c < C_COUNT; c++) free(r.cols[c]);
    free(r.fstart);
    free(r.idx);
    free(r.fuv);
    free(pos);
    free(remap);
    free(first);
    free(keep);
    free(elems);
    if (!ok) {
        scene_clear(&tmp);
        return false;
    }
    bool done = io_import_finish(s, &tmp, opt, rep, err, err_cap);
    rep->vertices = (int)kept;
    rep->faces = (int)faces;
    rep->seconds = tl_time_seconds() - t0;
    return done;
}

// --- Export ------------------------------------------------------------------------------------

#define PLY_BLOCKS 64

typedef struct PlyOut {
    const IomObj* e;
    bool uvs, normals, write_normals, ascii, triangulate;
    int rec;            // floats per written vertex
    vec3* items;        // normals per item (vertex of a smooth object, face of a flat one), file space
    uint32_t* loop_face;
    uint64_t* hash;
    uint32_t* rep;      // per loop: the first loop with the same vertex, UV and normal
    uint32_t* corner;   // per loop: the written vertex (object-local); NULL: the mesh vertices are written as they are
    uint32_t* src;      // per written vertex: its first loop
    uint32_t nverts, vbase;
    uint32_t block_n[PLY_BLOCKS];
    uint64_t fbytes[PLY_BLOCKS + 1]; // binary: offset of each face block's records from the object's first
    uint64_t nfaces, nidx;
    char* vout;         // binary: where the object's vertex / face records go
    char* fout;
    IomBuf* vparts;     // ASCII: one buffer per block
    IomBuf* fparts;
} PlyOut;

static inline uint32_t pblk(uint32_t n, int k) { return (uint32_t)((uint64_t)n * (uint32_t)k / PLY_BLOCKS); }
static inline uint32_t loop_item(const PlyOut* x, uint32_t l) { return iom_normal_item(x->e, l, x->loop_face[l]); }

static bool loop_equal(const void* ctx, uint32_t a, uint32_t b) {
    const PlyOut* x = ctx;
    const Mesh* m = x->e->m;
    if (m->loops[a] != m->loops[b]) return false;
    if (x->uvs && (m->uv[a][0] + 0.0f != m->uv[b][0] + 0.0f || m->uv[a][1] + 0.0f != m->uv[b][1] + 0.0f)) return false;
    if (x->normals) {
        vec3 p = x->items[loop_item(x, a)], q = x->items[loop_item(x, b)];
        if (p.x != q.x || p.y != q.y || p.z != q.z) return false;
    }
    return true;
}

static void ply_hash(void* arg, int k) {
    PlyOut* x = arg;
    const Mesh* m = x->e->m;
    for (uint32_t l = pblk(m->loop_count, k), e = pblk(m->loop_count, k + 1); l < e; l++) {
        uint64_t h = iom_hash64(m->loops[l] + 1ull);
        if (x->uvs) {
            float u = m->uv[l][0] + 0.0f, v = m->uv[l][1] + 0.0f;
            uint32_t a, b;
            memcpy(&a, &u, 4);
            memcpy(&b, &v, 4);
            h ^= iom_hash64(((uint64_t)a << 32) | b);
        }
        if (x->normals) {
            vec3 n = x->items[loop_item(x, l)];
            uint32_t a, b, c;
            memcpy(&a, &n.x, 4);
            memcpy(&b, &n.y, 4);
            memcpy(&c, &n.z, 4);
            h ^= iom_hash64(((uint64_t)a << 32 | b) ^ iom_hash64(c + 3ull));
        }
        x->hash[l] = h;
    }
}

static void ply_count_firsts(void* arg, int k) {
    PlyOut* x = arg;
    uint32_t n = 0;
    for (uint32_t l = pblk(x->e->m->loop_count, k), e = pblk(x->e->m->loop_count, k + 1); l < e; l++) n += x->rep[l] == l;
    x->block_n[k] = n;
}

static void ply_number_firsts(void* arg, int k) {
    PlyOut* x = arg;
    uint32_t c = x->block_n[k];
    for (uint32_t l = pblk(x->e->m->loop_count, k), e = pblk(x->e->m->loop_count, k + 1); l < e; l++)
        if (x->rep[l] == l) {
            x->src[c] = l;
            x->corner[l] = c++;
        }
}

static void ply_number_rest(void* arg, int k) {
    PlyOut* x = arg;
    for (uint32_t l = pblk(x->e->m->loop_count, k), e = pblk(x->e->m->loop_count, k + 1); l < e; l++)
        if (x->rep[l] != l) x->corner[l] = x->corner[x->rep[l]];
}

// Which loops become one written vertex. Without UVs and normals, the mesh vertices themselves.
static bool ply_split(PlyOut* x) {
    const Mesh* m = x->e->m;
    if (!x->uvs && !x->normals) {
        x->nverts = m->vert_count;
        return true;
    }
    size_t n = m->loop_count ? m->loop_count : 1;
    x->hash = malloc(sizeof *x->hash * n);
    x->rep = malloc(sizeof *x->rep * n);
    x->corner = malloc(sizeof *x->corner * n);
    x->src = malloc(sizeof *x->src * n);
    if (!x->hash || !x->rep || !x->corner || !x->src) return false;
    tl_parallel_for(PLY_BLOCKS, ply_hash, x);
    if (!iom_dedupe(m->loop_count, x->hash, loop_equal, x, x->rep)) return false;
    tl_parallel_for(PLY_BLOCKS, ply_count_firsts, x);
    uint32_t total = 0;
    for (int k = 0; k < PLY_BLOCKS; k++) {
        uint32_t c = x->block_n[k];
        x->block_n[k] = total;
        total += c;
    }
    tl_parallel_for(PLY_BLOCKS, ply_number_firsts, x);
    tl_parallel_for(PLY_BLOCKS, ply_number_rest, x);
    x->nverts = total;
    return true;
}

static void ply_vertices(void* arg, int k) {
    PlyOut* x = arg;
    const Mesh* m = x->e->m;
    IomBuf* b = x->ascii ? &x->vparts[k] : NULL;
    for (uint32_t i = pblk(x->nverts, k), e = pblk(x->nverts, k + 1); i < e; i++) {
        uint32_t l = x->corner ? x->src[i] : 0, v = x->corner ? m->loops[l] : i;
        vec3 p = iom_xf_point(&x->e->xf, m->co[v]);
        float rec[8];
        int c = 0;
        rec[c++] = p.x;
        rec[c++] = p.y;
        rec[c++] = p.z;
        if (x->write_normals) {
            vec3 nn = x->normals ? x->items[x->corner ? loop_item(x, l) : v] : v3(0, 0, 0);
            rec[c++] = nn.x;
            rec[c++] = nn.y;
            rec[c++] = nn.z;
        }
        if (x->uvs) {
            rec[c++] = x->corner ? m->uv[l][0] : 0.0f;
            rec[c++] = x->corner ? m->uv[l][1] : 0.0f;
        }
        if (!b) {
            memcpy(x->vout + (size_t)i * (size_t)x->rec * 4, rec, 4 * (size_t)c);
            continue;
        }
        char* o = iom_buf_need(b, 8 * 24 + 2);
        if (!o) return;
        char* w = o;
        for (int q = 0; q < c; q++) {
            if (q) *w++ = ' ';
            w = iom_put_g(w, rec[q]);
        }
        *w++ = '\n';
        b->len += (size_t)(w - o);
    }
}

static void ply_face_bytes(void* arg, int k) {
    PlyOut* x = arg;
    const Mesh* m = x->e->m;
    uint64_t bytes = 0;
    for (uint32_t f = pblk(m->face_count, k), e = pblk(m->face_count, k + 1); f < e; f++) {
        uint32_t c = m->face_size[f];
        bool tri = x->triangulate || c > 255;
        bytes += tri ? 13ull * (c - 2) : 1ull + 4ull * c;
    }
    x->fbytes[k] = bytes;
}

static void ply_faces(void* arg, int k) {
    PlyOut* x = arg;
    const Mesh* m = x->e->m;
    IomBuf* b = x->ascii ? &x->fparts[k] : NULL;
    char* out = b ? NULL : x->fout + x->fbytes[k];
    uint32_t ls[256];
    for (uint32_t f = pblk(m->face_count, k), e = pblk(m->face_count, k + 1); f < e; f++) {
        uint32_t c = m->face_size[f];
        bool tri = x->triangulate || c > 255;
        uint32_t* heap = c > 256 ? malloc(sizeof *heap * c) : NULL;
        if (c > 256 && !heap) {
            if (b) b->fail = true;
            return;
        }
        uint32_t* L = heap ? heap : ls;
        iom_face_loops(m, f, x->e->mirrored, L);
        for (uint32_t t = 0; t < (tri ? c - 2 : 1); t++) {
            uint32_t cnt = tri ? 3 : c;
            uint32_t idx[256];
            for (uint32_t q = 0; q < cnt; q++) {
                uint32_t l = tri ? (q == 0 ? L[0] : L[t + q]) : L[q];
                idx[q] = x->vbase + (x->corner ? x->corner[l] : m->loops[l]);
            }
            if (!b) {
                *out++ = (char)cnt;
                memcpy(out, idx, 4 * (size_t)cnt);
                out += 4 * (size_t)cnt;
                continue;
            }
            char* o = iom_buf_need(b, (size_t)cnt * 12 + 8);
            if (!o) break;
            char* w = iom_put_uint(o, cnt);
            for (uint32_t q = 0; q < cnt; q++) {
                *w++ = ' ';
                w = iom_put_uint(w, idx[q]);
            }
            *w++ = '\n';
            b->len += (size_t)(w - o);
        }
        free(heap);
    }
}

bool ply_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IomObj* list = NULL;
    int n = iom_export_objects(s, opt, &list);
    if (n < 0) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    bool ascii = opt->variant == 1;
    PlyOut* outs = calloc((size_t)(n ? n : 1), sizeof *outs);
    IomBuf* parts = calloc((size_t)(n ? n : 1) * 2 * PLY_BLOCKS, sizeof *parts);
    bool ok = outs && parts, any_uv = false;
    for (int i = 0; ok && i < n; i++) any_uv |= opt->uvs && iom_mesh_has_uvs(list[i].m);
    int rec = 3 + (opt->normals ? 3 : 0) + (any_uv ? 2 : 0);
    uint64_t nverts = 0, nfaces = 0, fbytes = 0;
    for (int i = 0; ok && i < n; i++) {
        PlyOut* x = &outs[i];
        const Mesh* m = list[i].m;
        x->e = &list[i];
        x->uvs = any_uv;
        x->write_normals = opt->normals;
        x->normals = opt->normals && m->face_count;
        x->ascii = ascii;
        x->triangulate = opt->triangulate;
        x->rec = rec;
        x->vparts = parts + (size_t)i * 2 * PLY_BLOCKS;
        x->fparts = x->vparts + PLY_BLOCKS;
        if (x->normals) {
            uint32_t ni = 0;
            x->items = iom_normal_items(&list[i], &ni);
            x->loop_face = mesh_loop_faces(m);
            ok = x->items && x->loop_face;
            for (uint32_t k = 0; ok && k < ni; k++) x->items[k] = v3_norm(iom_xf_dir(&list[i].nxf, x->items[k]));
        }
        if (ok) ok = ply_split(x);
        free(x->hash);
        x->hash = NULL;
        x->vbase = (uint32_t)nverts;
        nverts += x->nverts;
        tl_parallel_for(PLY_BLOCKS, ply_face_bytes, x);
        uint64_t off = 0;
        for (int k = 0; k < PLY_BLOCKS; k++) {
            uint64_t c = x->fbytes[k];
            x->fbytes[k] = off;
            off += c;
        }
        x->fbytes[PLY_BLOCKS] = off;
        fbytes += off;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t c = m->face_size[f];
            nfaces += opt->triangulate || c > 255 ? c - 2 : 1;
        }
        if (nverts >= UINT32_MAX) ok = false;
    }
    IomBuf head = { 0 }, body = { 0 };
    if (ok) {
        iom_buf_printf(&head, "ply\nformat %s 1.0\ncomment Created in Tlender\nelement vertex %llu\n",
                       ascii ? "ascii" : "binary_little_endian", (unsigned long long)nverts);
        iom_buf_puts(&head, "property float x\nproperty float y\nproperty float z\n");
        if (opt->normals) iom_buf_puts(&head, "property float nx\nproperty float ny\nproperty float nz\n");
        if (any_uv) iom_buf_puts(&head, "property float s\nproperty float t\n");
        iom_buf_printf(&head, "element face %llu\nproperty list uchar uint vertex_indices\nend_header\n", (unsigned long long)nfaces);
        if (!ascii) {
            size_t total = (size_t)nverts * 4 * (size_t)rec + (size_t)fbytes;
            ok = iom_buf_need(&body, total + 1) != NULL;
            body.len = total;
        }
    }
    // Vertices then faces, every object in parallel blocks
    char* vat = body.data;
    char* fat = body.data ? body.data + (size_t)nverts * 4 * (size_t)rec : NULL;
    for (int i = 0; ok && i < n; i++) {
        PlyOut* x = &outs[i];
        x->vout = vat;
        x->fout = fat;
        if (vat) vat += (size_t)x->nverts * 4 * (size_t)rec;
        if (fat) fat += x->fbytes[PLY_BLOCKS];
        tl_parallel_for(PLY_BLOCKS, ply_vertices, x);
        tl_parallel_for(PLY_BLOCKS, ply_faces, x);
    }
    if (ok) {
        int count = 0;
        IomBuf** order = malloc(sizeof *order * ((size_t)n * 2 * PLY_BLOCKS + 2));
        ok = order != NULL;
        if (ok) {
            order[count++] = &head;
            if (ascii) {
                for (int i = 0; i < n; i++)
                    for (int k = 0; k < PLY_BLOCKS; k++) order[count++] = &outs[i].vparts[k];
                for (int i = 0; i < n; i++)
                    for (int k = 0; k < PLY_BLOCKS; k++) order[count++] = &outs[i].fparts[k];
            } else {
                order[count++] = &body;
            }
            ok = iom_write_file(path, (IomBuf* const*)order, count, err, err_cap);
            free(order);
        }
    }
    if (!ok && err && err_cap && !err[0]) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    for (int i = 0; outs && i < n; i++) {
        free(outs[i].items);
        free(outs[i].loop_face);
        free(outs[i].rep);
        free(outs[i].corner);
        free(outs[i].src);
        free(outs[i].hash);
    }
    for (int i = 0; parts && i < n * 2 * PLY_BLOCKS; i++) iom_buf_free(&parts[i]);
    free(parts);
    free(outs);
    free(list);
    iom_buf_free(&head);
    iom_buf_free(&body);
    rep->objects = rep->meshes = n;
    rep->vertices = (int)nverts;
    rep->faces = (int)nfaces;
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}

static const char* const k_ply_variants[] = { N_("Binário"), "ASCII" };

const IoFormat g_io_ply = {
    IO_FMT_PLY, IO_CAT_DEFAULT, "Stanford PLY (.ply)", "ply", N_("Malha (pontos de scanners, impressão 3D), binária ou ASCII"),
    true, true,
    ply_import_file, ply_export_file,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_NORMALS | IO_OPT_MERGE_VERTS,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_APPLY_DEFORM | IO_OPT_NORMALS | IO_OPT_UVS | IO_OPT_TRIANGULATE | IO_OPT_VARIANT,
    NULL, 0, k_ply_variants, 2, ply_defaults,
};
