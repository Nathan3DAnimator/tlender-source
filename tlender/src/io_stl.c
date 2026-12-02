// STL (.stl) import and export, binary and ASCII, like Blender's C++ STL importer/exporter (io/stl). Import: binary
// when the size matches the triangle count of the header (so a binary file whose header starts with "solid" still
// reads as binary), else ASCII (every "solid" of the file into one mesh, polygons fanned into triangles); equal
// vertices welded (Blender always welds; the option can keep the triangles apart), degenerate triangles dropped, flat
// shading. Export: every written object's triangles in world space (file axes and scale) into one file, facet normals
// from the triangles, binary (default) or ASCII.
#include "io_obj_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "tasks.h"
#include "platform.h"

typedef struct StlRead {
    const IomFile* f;
    float (*pos)[3]; // 3 per triangle
    uint32_t ntri;
    // ASCII chunks
    size_t* starts;
    int nchunks;
    float (**cpos)[3];
    uint32_t* cn;
    uint32_t* ccap;
    uint32_t* cbad;
    bool fail;
} StlRead;

static void binary_tris(void* arg, int k) {
    StlRead* r = arg;
    uint32_t lo = (uint32_t)((uint64_t)r->ntri * (uint32_t)k / 64), hi = (uint32_t)((uint64_t)r->ntri * (uint32_t)(k + 1) / 64);
    const uint8_t* base = (const uint8_t*)r->f->data + 84;
    for (uint32_t t = lo; t < hi; t++) memcpy(r->pos[3 * t], base + (size_t)t * 50 + 12, 36);
}

// Starts of ASCII chunks: right after a newline, at a line starting with "facet"
static size_t facet_start(const char* d, size_t size, size_t pos) {
    while (pos < size) {
        while (pos < size && d[pos] != '\n') pos++;
        if (pos >= size) return size;
        pos++;
        const char* s = iom_skip_space(d + pos);
        if (strncmp(s, "facet", 5) == 0) return pos;
    }
    return size;
}

static bool push_vert(StlRead* r, int c, const float* v) {
    if (r->cn[c] == r->ccap[c]) {
        uint32_t cap = r->ccap[c] ? r->ccap[c] * 2 : 3072;
        float(*n)[3] = realloc(r->cpos[c], sizeof *n * cap);
        if (!n) return false;
        r->cpos[c] = n;
        r->ccap[c] = cap;
    }
    memcpy(r->cpos[c][r->cn[c]++], v, 12);
    return true;
}

static void ascii_chunk(void* arg, int c) {
    StlRead* r = arg;
    const char* p = r->f->data + r->starts[c];
    const char* end = r->f->data + r->starts[c + 1];
    float poly[64][3];
    int n = 0;
    while (p < end) {
        const char* s = iom_skip_space(p);
        const char* le = s;
        while (*le != '\n') le++;
        if (strncmp(s, "vertex", 6) == 0 && iom_is_space(s[6])) {
            float v[3] = { 0, 0, 0 };
            const char* q = s + 6;
            for (int i = 0; i < 3 && q; i++) q = iom_parse_float(q, &v[i]);
            if (n < 64) memcpy(poly[n++], v, 12);
        } else if (strncmp(s, "endloop", 7) == 0 || strncmp(s, "endfacet", 8) == 0) {
            if (n >= 3)
                for (int t = 1; t + 1 < n; t++)
                    if (!push_vert(r, c, poly[0]) || !push_vert(r, c, poly[t]) || !push_vert(r, c, poly[t + 1])) {
                        r->fail = true;
                        return;
                    }
            if (n > 0 && n < 3) r->cbad[c]++;
            n = 0;
        }
        p = le + 1;
    }
}

typedef struct DropJob {
    const uint32_t* idx;
    uint8_t* keep;
    uint32_t ntri;
} DropJob;

static void drop_degenerate(void* arg, int k) {
    DropJob* j = arg;
    uint32_t lo = (uint32_t)((uint64_t)j->ntri * (uint32_t)k / 64), hi = (uint32_t)((uint64_t)j->ntri * (uint32_t)(k + 1) / 64);
    for (uint32_t t = lo; t < hi; t++) {
        const uint32_t* v = j->idx + 3 * (size_t)t;
        j->keep[t] = v[0] != v[1] && v[1] != v[2] && v[0] != v[2];
    }
}

typedef struct StlFill {
    Mesh* m;
    const uint32_t* idx;
    const uint8_t* keep;
    const uint32_t* out; // per block: first output triangle
    uint32_t ntri;
} StlFill;

static void fill_block(void* arg, int k) {
    StlFill* j = arg;
    uint32_t lo = (uint32_t)((uint64_t)j->ntri * (uint32_t)k / 64), hi = (uint32_t)((uint64_t)j->ntri * (uint32_t)(k + 1) / 64);
    uint32_t o = j->out[k];
    for (uint32_t t = lo; t < hi; t++) {
        if (!j->keep[t]) continue;
        j->m->face_start[o] = 3 * o;
        j->m->face_size[o] = 3;
        memcpy(j->m->loops + 3 * (size_t)o, j->idx + 3 * (size_t)t, 12);
        o++;
    }
}

bool stl_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IomFile f;
    if (!iom_read_file(path, &f)) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível abrir %s."), path);
        return false;
    }
    StlRead r;
    memset(&r, 0, sizeof r);
    r.f = &f;
    bool ok = true, binary = false, truncated = false;
    uint32_t bad = 0;
    if (f.size >= 84) {
        uint32_t n;
        memcpy(&n, f.data + 80, 4);
        binary = (uint64_t)f.size == 84 + (uint64_t)n * 50;
        if (!binary) { // not ASCII either: a cut binary file, read what is there
            const char* q = iom_skip_space(f.data);
            if (strncmp(q, "solid", 5) != 0) {
                binary = true;
                truncated = true;
            }
        }
        if (binary) r.ntri = (uint32_t)((f.size - 84) / 50 < n ? (f.size - 84) / 50 : n);
    }
    if (binary) {
        r.pos = malloc(sizeof *r.pos * 3 * (size_t)(r.ntri ? r.ntri : 1));
        ok = r.pos != NULL;
        if (ok) tl_parallel_for(64, binary_tris, &r);
    } else {
        int threads = tl_pool_threads();
        int max = f.size < (1u << 20) ? 1 : threads * 4;
        if (g_iom_text_blocks > 0) max = g_iom_text_blocks;
        r.starts = malloc(sizeof *r.starts * (size_t)(max + 1));
        r.cpos = calloc((size_t)max, sizeof *r.cpos);
        r.cn = calloc((size_t)max, sizeof *r.cn);
        r.ccap = calloc((size_t)max, sizeof *r.ccap);
        r.cbad = calloc((size_t)max, sizeof *r.cbad);
        ok = r.starts && r.cpos && r.cn && r.ccap && r.cbad;
        if (ok) {
            r.starts[0] = 0;
            r.nchunks = 1;
            for (int k = 1; k < max; k++) {
                size_t p = facet_start(f.data, f.size, (size_t)((double)f.size * k / max));
                if (p > r.starts[r.nchunks - 1] && p < f.size) r.starts[r.nchunks++] = p;
            }
            r.starts[r.nchunks] = f.size;
            tl_parallel_for(r.nchunks, ascii_chunk, &r);
            ok = !r.fail;
            uint64_t total = 0;
            for (int c = 0; c < r.nchunks; c++) total += r.cn[c], bad += r.cbad[c];
            if (ok && total / 3 >= UINT32_MAX) ok = false;
            if (ok) {
                r.ntri = (uint32_t)(total / 3);
                r.pos = malloc(sizeof *r.pos * (size_t)(total ? total : 1));
                ok = r.pos != NULL;
                size_t at = 0;
                for (int c = 0; ok && c < r.nchunks; c++) {
                    memcpy(r.pos + at, r.cpos[c], sizeof *r.pos * r.cn[c]);
                    at += r.cn[c];
                }
            }
            for (int c = 0; c < r.nchunks; c++) free(r.cpos[c]);
        }
        free(r.starts);
        free(r.cpos);
        free(r.cn);
        free(r.ccap);
        free(r.cbad);
    }
    iom_file_free(&f);
    // Weld, drop degenerate triangles
    uint32_t ncorner = 3 * r.ntri, nverts = ncorner;
    uint32_t* idx = NULL;
    uint32_t* first = NULL;
    uint8_t* keep = NULL;
    if (ok) {
        idx = malloc(sizeof *idx * (ncorner ? ncorner : 1));
        keep = malloc(r.ntri ? r.ntri : 1);
        ok = idx && keep;
    }
    if (ok && opt->merge_vertices) {
        first = malloc(sizeof *first * (ncorner ? ncorner : 1));
        ok = first != NULL;
        if (ok) {
            nverts = iom_weld_exact((const float(*)[3])r.pos, ncorner, idx, first);
            ok = nverts != UINT32_MAX;
        }
    } else if (ok) {
        for (uint32_t i = 0; i < ncorner; i++) idx[i] = i;
    }
    uint32_t out[65], faces = 0, degenerate = 0;
    if (ok) {
        DropJob dj = { idx, keep, r.ntri };
        tl_parallel_for(64, drop_degenerate, &dj);
        for (int k = 0; k < 64; k++) {
            out[k] = faces;
            uint32_t lo = (uint32_t)((uint64_t)r.ntri * (uint32_t)k / 64), hi = (uint32_t)((uint64_t)r.ntri * (uint32_t)(k + 1) / 64);
            for (uint32_t t = lo; t < hi; t++) faces += keep[t];
        }
        degenerate = r.ntri - faces;
    }
    Scene tmp;
    scene_init_empty(&tmp);
    Mesh m;
    task_step(0.5f); // read and welded
    if (ok) ok = iom_mesh_alloc(&m, nverts, faces, 3 * faces);
    if (ok) {
        for (uint32_t v = 0; v < nverts; v++) {
            const float* p = r.pos[first ? first[v] : v];
            m.co[v] = v3(p[0], p[1], p[2]);
        }
        StlFill fj = { &m, idx, keep, out, r.ntri };
        tl_parallel_for(64, fill_block, &fj);
        task_step(0.7f);
        mesh_rebuild(&m);
        char stem[TL_NAME_LEN];
        iom_file_stem(path, stem, sizeof stem);
        ok = iom_add_mesh_object(&tmp, stem, &m, opt) >= 0;
    }
    free(r.pos);
    free(idx);
    free(first);
    free(keep);
    if (!ok) {
        scene_clear(&tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    if (truncated) io_report_warn(rep, TR("STL binário truncado: lidos %u triângulos"), r.ntri);
    if (degenerate) io_report_warn(rep, TR("%u triângulos degenerados ignorados"), degenerate);
    if (bad) io_report_warn(rep, TR("%u facetas com menos de 3 vértices ignoradas"), bad);
    bool done = io_import_finish(s, &tmp, opt, rep, err, err_cap);
    rep->vertices = (int)nverts;
    rep->faces = (int)faces;
    rep->seconds = tl_time_seconds() - t0;
    return done;
}

// --- Export ------------------------------------------------------------------------------------

typedef struct StlOut {
    const IomObj* objs;
    int n;
    const uint32_t* tri_base; // first triangle of each object
    bool ascii;
    char* bin;                // binary: the triangle records (50 bytes each)
    IomBuf* parts;            // ASCII: one buffer per object block
} StlOut;

static void tri_normal(const vec3* p, float* n) {
    vec3 c = v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0]));
    float l = v3_len(c);
    if (l > 0.0f) c = v3_scale(c, 1.0f / l);
    n[0] = c.x;
    n[1] = c.y;
    n[2] = c.z;
}

typedef struct StlJob {
    StlOut* o;
    int obj;
    int blocks;
} StlJob;

static void stl_block(void* arg, int k) {
    StlJob* j = arg;
    const IomObj* e = &j->o->objs[j->obj];
    const Mesh* m = e->m;
    uint32_t lo = (uint32_t)((uint64_t)m->face_count * (uint32_t)k / (uint32_t)j->blocks);
    uint32_t hi = (uint32_t)((uint64_t)m->face_count * (uint32_t)(k + 1) / (uint32_t)j->blocks);
    // The first triangle of face lo: count the faces before it in this object
    uint32_t t = j->o->tri_base[j->obj];
    for (uint32_t f = 0; f < lo; f++) t += m->face_size[f] - 2;
    IomBuf* b = j->o->ascii ? &j->o->parts[(size_t)j->obj * 64 + (size_t)k] : NULL;
    for (uint32_t f = lo; f < hi; f++) {
        uint32_t n = m->face_size[f], s = m->face_start[f];
        for (uint32_t i = 1; i + 1 < n; i++, t++) {
            uint32_t a = 0, bb = i, c = i + 1;
            if (e->mirrored) { // reversed corners
                bb = i + 1;
                c = i;
            }
            vec3 p[3] = { iom_xf_point(&e->xf, m->co[m->loops[s + a]]), iom_xf_point(&e->xf, m->co[m->loops[s + bb]]),
                          iom_xf_point(&e->xf, m->co[m->loops[s + c]]) };
            float nrm[3];
            tri_normal(p, nrm);
            if (!b) {
                char* r = j->o->bin + (size_t)t * 50;
                float rec[12] = { nrm[0], nrm[1], nrm[2], p[0].x, p[0].y, p[0].z, p[1].x, p[1].y, p[1].z, p[2].x, p[2].y, p[2].z };
                memcpy(r, rec, 48);
                r[48] = r[49] = 0;
                continue;
            }
            char* o = iom_buf_need(b, 400);
            if (!o) return;
            char* w = o;
            memcpy(w, "facet normal ", 13);
            w += 13;
            for (int q = 0; q < 3; q++) {
                if (q) *w++ = ' ';
                w = iom_put_g(w, nrm[q]);
            }
            memcpy(w, "\n outer loop\n", 13);
            w += 13;
            for (int v = 0; v < 3; v++) {
                memcpy(w, "  vertex ", 9);
                w += 9;
                w = iom_put_g(w, p[v].x);
                *w++ = ' ';
                w = iom_put_g(w, p[v].y);
                *w++ = ' ';
                w = iom_put_g(w, p[v].z);
                *w++ = '\n';
            }
            memcpy(w, " endloop\nendfacet\n", 18);
            w += 18;
            b->len += (size_t)(w - o);
        }
    }
}

bool stl_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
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
    StlOut o;
    memset(&o, 0, sizeof o);
    o.objs = list;
    o.n = n;
    o.ascii = opt->variant == 1;
    uint32_t* base = malloc(sizeof *base * (size_t)(n + 1));
    bool ok = base != NULL;
    uint64_t ntri = 0;
    for (int i = 0; ok && i < n; i++) {
        base[i] = (uint32_t)ntri;
        for (uint32_t f = 0; f < list[i].m->face_count; f++) ntri += list[i].m->face_size[f] - 2;
    }
    if (ntri >= UINT32_MAX) ok = false;
    o.tri_base = base;
    IomBuf head = { 0 }, tail = { 0 }, bin = { 0 };
    if (ok && !o.ascii) {
        char h[84];
        memset(h, 0, sizeof h);
        snprintf(h, 80, "Exported from Tlender"); // never "solid": readers would take it for ASCII
        uint32_t cnt = (uint32_t)ntri;
        memcpy(h + 80, &cnt, 4);
        iom_buf_put(&head, h, 84);
        o.bin = iom_buf_need(&bin, (size_t)ntri * 50 + 1);
        ok = o.bin != NULL;
        bin.len = (size_t)ntri * 50;
    } else if (ok) {
        iom_buf_puts(&head, "solid Tlender\n");
        iom_buf_puts(&tail, "endsolid Tlender\n");
        o.parts = calloc((size_t)(n ? n : 1) * 64, sizeof *o.parts);
        ok = o.parts != NULL;
    }
    for (int i = 0; ok && i < n; i++) {
        StlJob j = { &o, i, list[i].m->face_count < 4096 ? 1 : 64 };
        tl_parallel_for(j.blocks, stl_block, &j);
    }
    if (ok) {
        int count = 0;
        IomBuf** parts = malloc(sizeof *parts * ((size_t)n * 64 + 3));
        ok = parts != NULL;
        if (ok) {
            parts[count++] = &head;
            if (o.ascii)
                for (int i = 0; i < n * 64; i++) parts[count++] = &o.parts[i];
            else
                parts[count++] = &bin;
            parts[count++] = &tail;
            ok = iom_write_file(path, (IomBuf* const*)parts, count, err, err_cap);
        } else if (err && err_cap) {
            snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        }
        free(parts);
    } else if (err && err_cap) {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    }
    uint32_t verts = 0;
    for (int i = 0; i < n; i++) verts += list[i].m->vert_count;
    for (int i = 0; o.parts && i < n * 64; i++) iom_buf_free(&o.parts[i]);
    free(o.parts);
    iom_buf_free(&head);
    iom_buf_free(&tail);
    iom_buf_free(&bin);
    free(base);
    free(list);
    rep->objects = rep->meshes = n;
    rep->vertices = (int)verts;
    rep->faces = (int)ntri;
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}

static void stl_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    imp->merge_vertices = true; // Blender's STL defaults: Y forward, Z up (Tlender's); it always welds
    exp->apply_deform = true;
    exp->variant = 0;
}

static const char* const k_stl_variants[] = { N_("Binário"), "ASCII" };

const IoFormat g_io_stl = {
    IO_FMT_STL, IO_CAT_DEFAULT, "STL (.stl)", "stl", N_("Triângulos para impressão 3D, binário ou ASCII"),
    true, true,
    stl_import_file, stl_export_file,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_MERGE_VERTS,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_APPLY_DEFORM | IO_OPT_VARIANT,
    NULL, 0, k_stl_variants, 2, stl_defaults,
};
