// Wavefront OBJ (.obj + .mtl) import, like Blender's C++ importer (io/wavefront_obj): one object per "o" (and per "g"
// as a variant), only the vertices each object uses in file order, n-gons, negative indices, faces with repeated
// vertices fixed, duplicate faces removed (Validate Meshes), material slots in order of first "usemtl", the axes and
// scale on the object. The file is read whole and parsed in parallel blocks of lines: a first pass counts the "v",
// "vt" and "vn" lines of each block so the second knows where its vertices go and resolves negative indices.
// The export is in io_obj_export.c, the MTL in io_obj_mtl.c.
#include "io_obj_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "tasks.h"
#include "platform.h"

#define OBJ_INVALID INT32_MIN

typedef struct ObjCorner {
    int32_t v, vt, vn; // 0-based; -1: none; OBJ_INVALID: index 0 or unreadable
} ObjCorner;

typedef enum ObjEventKind { EV_OBJECT, EV_GROUP, EV_USEMTL, EV_SMOOTH, EV_MTLLIB } ObjEventKind;
typedef struct ObjEvent {
    uint8_t kind, smooth;
    uint32_t face;     // faces of the block before it
    uint32_t str, len; // name in the block's string pool
} ObjEvent;

typedef struct ObjChunk {
    size_t begin, end;
    uint32_t nv, nvt, nvn;            // counts (first pass)
    uint32_t v_base, vt_base, vn_base;
    uint32_t* fsize;                  // faces: corner counts
    uint32_t nf, fcap;
    ObjCorner* corners;
    uint32_t nc, ccap;
    ObjEvent* ev;
    uint32_t nev, evcap;
    IomBuf strings;
    uint32_t colors, edges, points, curves, unknown;
    uint32_t f_base, c_base;          // global offsets
    bool fail;
} ObjChunk;

typedef struct ObjParse {
    const char* data;
    ObjChunk* chunks;
    int nchunks;
    float (*pos)[3];
    float (*uv)[2];
    float (*nrm)[3];
} ObjParse;

// --- First pass: counts ------------------------------------------------------------------------

// End of a logical line starting at p (the '\n' that ends it, continuations with '\' included).
static const char* logical_end(const char* p, bool* continued) {
    *continued = false;
    const char* lo = p;
    for (;;) {
        while (*p != '\n') p++;
        const char* q = p;
        while (q > lo && q[-1] == '\r') q--;
        if (q == lo || q[-1] != '\\') return p;
        *continued = true;
        if (p[1] == '\0') return p;
        lo = ++p;
    }
}

// Vertex statements (both passes must agree): 1 "v", 2 "vt", 3 "vn", 0 anything else. s is after the spaces.
static inline int vertex_kind(const char* s) {
    if (s[0] != 'v') return 0;
    if (s[1] == ' ' || s[1] == '\t') return 1;
    if ((s[1] == 't' || s[1] == 'n') && (s[2] == ' ' || s[2] == '\t')) return s[1] == 't' ? 2 : 3;
    return 0;
}

static void obj_count(void* arg, int c) {
    ObjParse* P = arg;
    ObjChunk* ch = &P->chunks[c];
    const char* p = P->data + ch->begin;
    const char* end = P->data + ch->end;
    while (p < end) {
        const char* s = iom_skip_space(p);
        int k = vertex_kind(s);
        ch->nv += k == 1;
        ch->nvt += k == 2;
        ch->nvn += k == 3;
        bool cont;
        p = logical_end(p, &cont) + 1;
    }
}

// --- Second pass: parse ------------------------------------------------------------------------

static bool push_event(ObjChunk* ch, int kind, int smooth, const char* s, const char* e) {
    if (ch->nev == ch->evcap) {
        uint32_t cap = ch->evcap ? ch->evcap * 2 : 64;
        ObjEvent* n = realloc(ch->ev, sizeof *n * cap);
        if (!n) return false;
        ch->ev = n;
        ch->evcap = cap;
    }
    while (s < e && iom_is_space(*s)) s++;
    while (e > s && iom_is_space(e[-1])) e--;
    ObjEvent* ev = &ch->ev[ch->nev++];
    ev->kind = (uint8_t)kind;
    ev->smooth = (uint8_t)smooth;
    ev->face = ch->nf;
    ev->str = (uint32_t)ch->strings.len;
    ev->len = (uint32_t)(e - s);
    iom_buf_put(&ch->strings, s, (size_t)(e - s));
    iom_buf_put(&ch->strings, "", 1);
    return !ch->strings.fail;
}

static inline int32_t resolve(int64_t i, uint32_t count_so_far) {
    if (i > 0) return i - 1 <= INT32_MAX ? (int32_t)(i - 1) : OBJ_INVALID;
    if (i < 0) {
        int64_t r = (int64_t)count_so_far + i;
        return r >= 0 ? (int32_t)r : OBJ_INVALID;
    }
    return OBJ_INVALID;
}

static bool is_word(const char* s, int n, const char* w) { return n == (int)strlen(w) && memcmp(s, w, (size_t)n) == 0; }

static void parse_line(ObjParse* P, ObjChunk* ch, const char* s, const char* le, uint32_t* iv, uint32_t* ivt,
                       uint32_t* ivn) {
    s = iom_skip_space(s);
    int vk = vertex_kind(s);
    int n = iom_word_len(s);
    if (!n || s[0] == '#') return;
    const char* a = s + n;
    if (vk == 1) {
        float* d = P->pos[*iv];
        d[0] = d[1] = d[2] = 0.0f;
        const char* q = a;
        int k = 0;
        for (; k < 3; k++) {
            const char* e = iom_parse_float(q, &d[k]);
            if (!e) break;
            q = e;
        }
        float extra;
        int more = 0;
        while (more < 4 && (q = iom_parse_float(q, &extra)) != NULL) more++;
        if (more >= 3) ch->colors++;
        (*iv)++;
        return;
    }
    if (vk == 2) {
        float* d = P->uv[*ivt];
        d[0] = d[1] = 0.0f;
        const char* q = iom_parse_float(a, &d[0]);
        if (q) iom_parse_float(q, &d[1]);
        (*ivt)++;
        return;
    }
    if (vk == 3) {
        float* d = P->nrm[*ivn];
        d[0] = d[1] = d[2] = 0.0f;
        const char* q = a;
        for (int k = 0; k < 3 && q; k++) q = iom_parse_float(q, &d[k]);
        (*ivn)++;
        return;
    }
    if (n == 1 && s[0] == 'f') {
        uint32_t corners = 0;
        const char* q = a;
        for (;;) {
            q = iom_skip_space(q);
            if (q >= le || *q == '\n') break;
            int64_t vi, ti = 0, ni = 0;
            const char* e = iom_parse_int(q, &vi);
            ObjCorner c = { OBJ_INVALID, -1, -1 };
            if (e) {
                c.v = resolve(vi, *iv);
                q = e;
                if (*q == '/') {
                    q++;
                    if (*q != '/') {
                        e = iom_parse_int(q, &ti);
                        if (e) {
                            c.vt = resolve(ti, *ivt);
                            q = e;
                        }
                    }
                    if (*q == '/') {
                        q++;
                        e = iom_parse_int(q, &ni);
                        if (e) {
                            c.vn = resolve(ni, *ivn);
                            q = e;
                        }
                    }
                }
            }
            while (q < le && !iom_is_space(*q) && *q != '\n') q++; // junk after a corner
            if (ch->nc == ch->ccap) {
                uint32_t cap = ch->ccap ? ch->ccap * 2 : 1024;
                ObjCorner* nc = realloc(ch->corners, sizeof *nc * cap);
                if (!nc) {
                    ch->fail = true;
                    return;
                }
                ch->corners = nc;
                ch->ccap = cap;
            }
            ch->corners[ch->nc++] = c;
            corners++;
        }
        if (ch->nf == ch->fcap) {
            uint32_t cap = ch->fcap ? ch->fcap * 2 : 256;
            uint32_t* nf = realloc(ch->fsize, sizeof *nf * cap);
            if (!nf) {
                ch->fail = true;
                return;
            }
            ch->fsize = nf;
            ch->fcap = cap;
        }
        ch->fsize[ch->nf++] = corners;
        return;
    }
    if (n == 1 && (s[0] == 'l' || s[0] == 'p')) {
        int64_t x;
        uint32_t k = 0;
        for (const char* q = a; (q = iom_parse_int(q, &x)) != NULL;) {
            k++;
            while (*q == '/' || (*q >= '0' && *q <= '9') || *q == '-') q++;
        }
        if (s[0] == 'l') ch->edges += k > 1 ? k - 1 : 0;
        else ch->points += k;
        return;
    }
    if (n == 1 && (s[0] == 'o' || s[0] == 'g')) {
        if (!push_event(ch, s[0] == 'o' ? EV_OBJECT : EV_GROUP, 0, a, le)) ch->fail = true;
        return;
    }
    if (n == 1 && s[0] == 's') {
        const char* q = iom_skip_space(a);
        bool off = q >= le || *q == '\n' || strncmp(q, "off", 3) == 0 || (q[0] == '0' && (iom_is_space(q[1]) || q[1] == '\n'));
        if (!push_event(ch, EV_SMOOTH, off ? 0 : 1, a, a)) ch->fail = true;
        return;
    }
    if (is_word(s, n, "usemtl")) {
        if (!push_event(ch, EV_USEMTL, 0, a, le)) ch->fail = true;
        return;
    }
    if (is_word(s, n, "mtllib")) {
        if (!push_event(ch, EV_MTLLIB, 0, a, le)) ch->fail = true;
        return;
    }
    if (is_word(s, n, "cstype") || is_word(s, n, "curv") || is_word(s, n, "curv2") || is_word(s, n, "surf")) {
        ch->curves++;
        return;
    }
    if (is_word(s, n, "vp") || is_word(s, n, "deg") || is_word(s, n, "parm") || is_word(s, n, "end") ||
        is_word(s, n, "trim") || is_word(s, n, "hole") || is_word(s, n, "bmat") || is_word(s, n, "step") ||
        is_word(s, n, "scrv") || is_word(s, n, "sp") || is_word(s, n, "con") || is_word(s, n, "mg") ||
        is_word(s, n, "bevel") || is_word(s, n, "c_interp") || is_word(s, n, "d_interp") || is_word(s, n, "lod") ||
        is_word(s, n, "usemap") || is_word(s, n, "maplib") || is_word(s, n, "shadow_obj") ||
        is_word(s, n, "trace_obj") || is_word(s, n, "ctech") || is_word(s, n, "stech") || is_word(s, n, "call") ||
        is_word(s, n, "csh"))
        return;
    ch->unknown++;
}

static void obj_parse(void* arg, int c) {
    ObjParse* P = arg;
    ObjChunk* ch = &P->chunks[c];
    const char* p = P->data + ch->begin;
    const char* end = P->data + ch->end;
    uint32_t iv = ch->v_base, ivt = ch->vt_base, ivn = ch->vn_base;
    char* joined = NULL;
    size_t jcap = 0;
    while (p < end && !ch->fail) {
        bool cont;
        const char* le = logical_end(p, &cont);
        if (!cont) {
            parse_line(P, ch, p, le, &iv, &ivt, &ivn);
        } else { // the continued line joined into one, the '\' and line breaks as spaces
            size_t len = (size_t)(le - p);
            if (len + 2 > jcap) {
                char* j = realloc(joined, len + 2);
                if (!j) {
                    ch->fail = true;
                    break;
                }
                joined = j;
                jcap = len + 2;
            }
            size_t k = 0;
            for (const char* q = p; q < le; q++) {
                if (*q == '\\') {
                    const char* r = q + 1;
                    while (*r == '\r') r++;
                    if (*r == '\n') {
                        joined[k++] = ' ';
                        q = r;
                        continue;
                    }
                }
                joined[k++] = *q == '\n' ? ' ' : *q;
            }
            joined[k] = '\n';
            joined[k + 1] = '\0';
            parse_line(P, ch, joined, joined + k, &iv, &ivt, &ivn);
        }
        p = le + 1;
    }
    free(joined);
}

// --- Geometries --------------------------------------------------------------------------------

typedef struct NameTable {
    char** names;
    int count, cap;
} NameTable;

static int name_intern(NameTable* t, const char* s) {
    for (int i = t->count - 1; i >= 0; i--)
        if (strcmp(t->names[i], s) == 0) return i;
    if (t->count == t->cap) {
        int cap = t->cap ? t->cap * 2 : 16;
        char** n = realloc(t->names, sizeof *n * (size_t)cap);
        if (!n) return -1;
        t->names = n;
        t->cap = cap;
    }
    size_t len = strlen(s);
    char* c = malloc(len + 1);
    if (!c) return -1;
    memcpy(c, s, len + 1);
    t->names[t->count] = c;
    return t->count++;
}

static void name_table_free(NameTable* t) {
    for (int i = 0; i < t->count; i++) free(t->names[i]);
    free(t->names);
    memset(t, 0, sizeof *t);
}

typedef struct ObjGeom {
    char name[TL_NAME_LEN];
    uint32_t f0, f1;
    int mats[TL_MAX_SLOTS]; // material names (NameTable index) of the slots
    int mat_count;
    bool mat_overflow;
} ObjGeom;

typedef struct ObjBuild {
    ObjParse* P;
    uint32_t nv, nvt, nvn, nf, nc;
    uint32_t* fstart;     // [nf + 1] into corners
    ObjCorner* corners;
    uint8_t* fslot;       // material slot of each face
    uint8_t* fsmooth;
    uint16_t* fgroup;     // "g" group of each face (vertex groups variant), 0xffff none
    int32_t* vmap;        // global vertex -> local of the current geometry, -1
    // Current geometry
    const ObjGeom* g;
    uint8_t* status;      // per face of the geometry: 0 keep, 1 drop (invalid), 2 fix (repeated vertices), 3 duplicate
    int blocks;
    uint32_t* block_lo;   // per block: first face; its counts below
    uint32_t* block_faces;
    uint32_t* block_loops;
    int32_t* block_min;
    int32_t* block_max;
    uint32_t* block_bad;
    uint32_t* block_fixed;
    uint32_t* block_smooth;
    uint32_t* block_nfaces;   // faces whose corners all have normals
    uint32_t* block_nsmooth;  // ...whose normals differ from the face's
    uint64_t* fhash;
    Mesh* m;
    uint32_t* out_face;   // per block: first output face; per block first output loop in out_loop
    uint32_t* out_loop;
} ObjBuild;

static inline uint32_t blk_lo(const ObjBuild* b, int k) {
    uint32_t n = b->g->f1 - b->g->f0;
    return b->g->f0 + (uint32_t)((uint64_t)n * (uint32_t)k / (uint32_t)b->blocks);
}

// Distinct vertices of a face in order (first occurrence kept): their corner positions in keep; returns the count.
static uint32_t distinct_corners(const ObjCorner* c, uint32_t n, uint32_t* keep) {
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        bool dup = false;
        for (uint32_t j = 0; j < k && !dup; j++) dup = c[keep[j]].v == c[i].v;
        if (!dup) keep[k++] = i;
    }
    return k;
}

static void geom_validate(void* arg, int k) {
    ObjBuild* b = arg;
    uint32_t lo = blk_lo(b, k), hi = blk_lo(b, k + 1);
    int32_t vmin = INT32_MAX, vmax = -1;
    uint32_t bad = 0, fixed = 0;
    uint32_t keep[64];
    for (uint32_t f = lo; f < hi; f++) {
        const ObjCorner* c = b->corners + b->fstart[f];
        uint32_t n = b->fstart[f + 1] - b->fstart[f];
        uint8_t st = 0;
        for (uint32_t i = 0; i < n && st == 0; i++)
            if (c[i].v < 0 || (uint32_t)c[i].v >= b->nv) st = 1;
        if (st == 0 && n < 3) st = 1;
        if (st == 0) {
            bool dup = false;
            if (n <= 64) {
                for (uint32_t i = 1; i < n && !dup; i++)
                    for (uint32_t j = 0; j < i && !dup; j++) dup = c[i].v == c[j].v;
            } else {
                for (uint32_t i = 1; i < n && !dup; i++)
                    for (uint32_t j = 0; j < i && !dup; j++) dup = c[i].v == c[j].v;
            }
            if (dup) {
                uint32_t d = n <= 64 ? distinct_corners(c, n, keep) : 0;
                st = d >= 3 ? 2 : 1;
                if (st == 2) fixed++;
            }
        } else {
            bad += n >= 3;
        }
        b->status[f - b->g->f0] = st;
        if (st == 1) continue;
        for (uint32_t i = 0; i < n; i++) {
            int32_t v = c[i].v;
            b->vmap[v] = 0; // used (same value from every thread)
            if (v < vmin) vmin = v;
            if (v > vmax) vmax = v;
        }
    }
    b->block_min[k] = vmin;
    b->block_max[k] = vmax;
    b->block_bad[k] = bad;
    b->block_fixed[k] = fixed;
}

// Order-independent hash of a face's vertex set (duplicate faces: Blender's Validate).
static void geom_hash(void* arg, int k) {
    ObjBuild* b = arg;
    uint32_t lo = blk_lo(b, k), hi = blk_lo(b, k + 1);
    for (uint32_t f = lo; f < hi; f++) {
        uint32_t i = f - b->g->f0;
        if (b->status[i] == 1) {
            b->fhash[i] = iom_hash64(0xdead0000ull + i); // never equal to another
            continue;
        }
        const ObjCorner* c = b->corners + b->fstart[f];
        uint32_t n = b->fstart[f + 1] - b->fstart[f];
        uint64_t sum = 0, x = 0;
        uint32_t cnt = 0;
        for (uint32_t j = 0; j < n; j++) {
            bool dup = false;
            for (uint32_t q = 0; q < j && b->status[i] == 2 && !dup; q++) dup = c[q].v == c[j].v;
            if (dup) continue;
            uint64_t h = iom_hash64((uint64_t)c[j].v + 1);
            sum += h;
            x ^= h * 0x9E3779B97F4A7C15ull;
            cnt++;
        }
        b->fhash[i] = iom_hash64(sum ^ (x << 1) ^ cnt);
    }
}

static int cmp_i32(const void* a, const void* b) {
    int32_t x = *(const int32_t*)a, y = *(const int32_t*)b;
    return (x > y) - (x < y);
}

static uint32_t sorted_set(const ObjBuild* b, uint32_t f, int32_t* out, uint32_t cap) {
    const ObjCorner* c = b->corners + b->fstart[f];
    uint32_t n = b->fstart[f + 1] - b->fstart[f], k = 0;
    for (uint32_t j = 0; j < n && k < cap; j++) {
        bool dup = false;
        for (uint32_t q = 0; q < k && !dup; q++) dup = out[q] == c[j].v;
        if (!dup) out[k++] = c[j].v;
    }
    qsort(out, k, sizeof *out, cmp_i32);
    return k;
}

static bool face_equal(const void* ctx, uint32_t a, uint32_t bb) {
    const ObjBuild* b = ctx;
    uint32_t fa = b->g->f0 + a, fb = b->g->f0 + bb;
    if (b->status[a] == 1 || b->status[bb] == 1) return false;
    int32_t sa[128], sb[128];
    uint32_t na = sorted_set(b, fa, sa, 128), nb = sorted_set(b, fb, sb, 128);
    return na == nb && memcmp(sa, sb, sizeof *sa * na) == 0;
}

static void geom_count(void* arg, int k) {
    ObjBuild* b = arg;
    uint32_t lo = blk_lo(b, k), hi = blk_lo(b, k + 1), faces = 0, loops = 0;
    uint32_t keep[64];
    for (uint32_t f = lo; f < hi; f++) {
        uint8_t st = b->status[f - b->g->f0];
        if (st == 1 || st == 3) continue;
        uint32_t n = b->fstart[f + 1] - b->fstart[f];
        if (st == 2) n = distinct_corners(b->corners + b->fstart[f], n, keep);
        faces++;
        loops += n;
    }
    b->block_faces[k] = faces;
    b->block_loops[k] = loops;
}

static void geom_fill(void* arg, int k) {
    ObjBuild* b = arg;
    Mesh* m = b->m;
    const ObjParse* P = b->P;
    uint32_t lo = blk_lo(b, k), hi = blk_lo(b, k + 1);
    uint32_t of = b->out_face[k], ol = b->out_loop[k];
    uint32_t smooth = 0, nfaces = 0, nsmooth = 0;
    uint32_t keep[64], all[1];
    (void)all;
    for (uint32_t f = lo; f < hi; f++) {
        uint8_t st = b->status[f - b->g->f0];
        if (st == 1 || st == 3) continue;
        const ObjCorner* c = b->corners + b->fstart[f];
        uint32_t n = b->fstart[f + 1] - b->fstart[f];
        uint32_t cnt = st == 2 ? distinct_corners(c, n, keep) : n;
        m->face_start[of] = ol;
        m->face_size[of] = cnt;
        m->face_mat[of] = b->fslot[f];
        smooth += b->fsmooth[f];
        uint8_t fl = b->fsmooth[f] ? 1 : 0;
        bool has_n = true;
        vec3 nr = v3(0, 0, 0);
        for (uint32_t i = 0; i < cnt; i++) {
            const ObjCorner* cc = &c[st == 2 ? keep[i] : i];
            m->loops[ol + i] = (uint32_t)b->vmap[cc->v];
            if (cc->vt >= 0 && (uint32_t)cc->vt < b->nvt) {
                m->uv[ol + i][0] = P->uv[cc->vt][0];
                m->uv[ol + i][1] = P->uv[cc->vt][1];
            }
            if (cc->vn < 0 || (uint32_t)cc->vn >= b->nvn) has_n = false;
            // Newell's normal of the face from the file's positions
            const float* p0 = P->pos[cc->v];
            const float* p1 = P->pos[c[st == 2 ? keep[(i + 1) % cnt] : (i + 1) % cnt].v];
            nr.x += (p0[1] - p1[1]) * (p0[2] + p1[2]);
            nr.y += (p0[2] - p1[2]) * (p0[0] + p1[0]);
            nr.z += (p0[0] - p1[0]) * (p0[1] + p1[1]);
        }
        if (has_n) {
            nfaces++;
            fl |= 4;
            nr = v3_norm(nr);
            bool differs = false;
            for (uint32_t i = 0; i < cnt && !differs; i++) {
                const float* q = P->nrm[c[st == 2 ? keep[i] : i].vn];
                float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
                if (len > 0.0f) differs = (q[0] * nr.x + q[1] * nr.y + q[2] * nr.z) / len < 0.99995f;
            }
            nsmooth += differs;
            if (differs) fl |= 2;
        }
        m->fflag[of] = fl; // resolved by geom_build: bit 0 "s", bit 1 normals off the face's, bit 2 has normals
        of++;
        ol += cnt;
    }
    b->block_smooth[k] = smooth;
    b->block_nfaces[k] = nfaces;
    b->block_nsmooth[k] = nsmooth;
}

typedef struct CopyJob {
    float (*dst)[3];
    const float (*src)[3];
    const uint32_t* first;
    uint32_t n;
    int32_t* vmap;
} CopyJob;

static void copy_positions(void* arg, int k) {
    CopyJob* j = arg;
    uint32_t lo = (uint32_t)((uint64_t)j->n * (uint32_t)k / 64), hi = (uint32_t)((uint64_t)j->n * (uint32_t)(k + 1) / 64);
    for (uint32_t i = lo; i < hi; i++) {
        const float* s = j->src[j->first[i]];
        j->dst[i][0] = s[0];
        j->dst[i][1] = s[1];
        j->dst[i][2] = s[2];
    }
}

static void reset_vmap(void* arg, int k) {
    CopyJob* j = arg;
    uint32_t lo = (uint32_t)((uint64_t)j->n * (uint32_t)k / 64), hi = (uint32_t)((uint64_t)j->n * (uint32_t)(k + 1) / 64);
    for (uint32_t i = lo; i < hi; i++) j->vmap[j->first[i]] = -1;
}

typedef struct ObjStats {
    uint32_t bad, fixed, dup, empty_geoms, slot_overflow;
} ObjStats;

// The mesh of one geometry into the import scene. Returns the object, -1 when the geometry has no valid face (or
// without memory: *oom).
static int build_geometry(ObjBuild* b, const ObjGeom* g, Scene* tmp, const IoImportOptions* opt, const int* mat_of,
                          const NameTable* groups, ObjStats* st, bool* oom) {
    uint32_t nfaces = g->f1 - g->f0;
    if (!nfaces) return -1;
    b->g = g;
    b->blocks = nfaces < 8192 ? 1 : (int)(nfaces / 8192 < 256 ? nfaces / 8192 : 256);
    int B = b->blocks;
    b->status = malloc(nfaces);
    b->fhash = malloc(sizeof *b->fhash * nfaces);
    uint32_t* rep = malloc(sizeof *rep * nfaces);
    uint32_t* arrays = calloc((size_t)B * 12 + 2, sizeof(uint32_t));
    if (!b->status || !b->fhash || !rep || !arrays) {
        free(b->status);
        free(b->fhash);
        free(rep);
        free(arrays);
        *oom = true;
        return -1;
    }
    b->block_faces = arrays;
    b->block_loops = arrays + B;
    b->block_min = (int32_t*)(arrays + 2 * B);
    b->block_max = (int32_t*)(arrays + 3 * B);
    b->block_bad = arrays + 4 * B;
    b->block_fixed = arrays + 5 * B;
    b->block_smooth = arrays + 6 * B;
    b->block_nfaces = arrays + 7 * B;
    b->block_nsmooth = arrays + 8 * B;
    b->out_face = arrays + 9 * B;
    b->out_loop = arrays + 10 * B;
    tl_parallel_for(B, geom_validate, b);
    int32_t vmin = INT32_MAX, vmax = -1;
    for (int k = 0; k < B; k++) {
        if (b->block_min[k] < vmin) vmin = b->block_min[k];
        if (b->block_max[k] > vmax) vmax = b->block_max[k];
        st->bad += b->block_bad[k];
        st->fixed += b->block_fixed[k];
    }
    // Duplicate faces (the same vertex set): the later ones go
    tl_parallel_for(B, geom_hash, b);
    if (!iom_dedupe(nfaces, b->fhash, face_equal, b, rep)) {
        *oom = true;
    } else {
        for (uint32_t i = 0; i < nfaces; i++)
            if (rep[i] != i && b->status[i] != 1) {
                b->status[i] = 3;
                st->dup++;
            }
    }
    tl_parallel_for(B, geom_count, b);
    uint32_t faces = 0, loops = 0;
    for (int k = 0; k < B; k++) {
        b->out_face[k] = faces;
        b->out_loop[k] = loops;
        faces += b->block_faces[k];
        loops += b->block_loops[k];
    }
    // Local vertices: the used ones in file order
    uint32_t nverts = 0;
    uint32_t* first = NULL;
    if (vmax >= 0) {
        for (int32_t v = vmin; v <= vmax; v++) nverts += b->vmap[v] == 0;
        first = malloc(sizeof *first * (nverts ? nverts : 1));
        if (first) {
            uint32_t k = 0;
            for (int32_t v = vmin; v <= vmax; v++)
                if (b->vmap[v] == 0) {
                    first[k] = (uint32_t)v;
                    b->vmap[v] = (int32_t)k++;
                }
        }
    }
    int obj = -1;
    Mesh m;
    if (!*oom && faces && first && iom_mesh_alloc(&m, nverts, faces, loops)) {
        CopyJob cj = { (float(*)[3])m.co, (const float(*)[3])b->P->pos, first, nverts, b->vmap };
        tl_parallel_for(64, copy_positions, &cj);
        b->m = &m;
        tl_parallel_for(B, geom_fill, b);
        uint32_t nfa = 0;
        for (int k = 0; k < B; k++) nfa += b->block_nfaces[k];
        // Vertex groups from "g" (variant): weight 1 for the vertices of the faces of each group
        if (b->fgroup && groups->count) {
            int* gid = malloc(sizeof *gid * (size_t)groups->count);
            if (gid) {
                for (int i = 0; i < groups->count; i++) gid[i] = -1;
                uint32_t of = 0;
                for (uint32_t f = g->f0; f < g->f1; f++) {
                    uint8_t s = b->status[f - g->f0];
                    if (s == 1 || s == 3) continue;
                    uint16_t gr = b->fgroup[f];
                    if (gr != 0xffff) {
                        if (gid[gr] < 0) gid[gr] = mesh_vgroup_add(&m, groups->names[gr]);
                        if (gid[gr] >= 0)
                            for (uint32_t i = 0; i < m.face_size[of]; i++)
                                m.vgroups[gid[gr]].w[m.loops[m.face_start[of] + i]] = 1.0f;
                    }
                    of++;
                }
                free(gid);
            }
        }
        // Smooth shading per face: by the normals when the faces have them (what Blender 4.5+ shows through custom
        // normals), else by "s"
        bool by_normals = opt->smooth_from_normals && nfa * 2 > faces;
        for (uint32_t f = 0; f < m.face_count; f++) {
            uint8_t v = m.fflag[f];
            bool s = by_normals && (v & 4) ? (v & 2) != 0 : (v & 1) != 0;
            m.fflag[f] = s ? MESH_FACE_SMOOTH : 0;
        }
        mesh_rebuild(&m);
        obj = iom_add_mesh_object(tmp, g->name, &m, opt);
        if (obj >= 0) {
            Object* o = &tmp->objects[obj];
            for (int k = 0; k < g->mat_count; k++) o->mat_slots[k] = mat_of[g->mats[k]];
            o->slot_count = g->mat_count;
            o->active_slot = 0;
        } else {
            *oom = true;
        }
    } else if (faces) {
        *oom = true;
    }
    if (first) {
        CopyJob cj = { NULL, NULL, first, nverts, b->vmap };
        tl_parallel_for(64, reset_vmap, &cj);
    }
    for (int32_t v = vmin; vmax >= 0 && v <= vmax && !first; v++) b->vmap[v] = -1;
    free(first);
    free(b->status);
    free(b->fhash);
    free(rep);
    free(arrays);
    b->status = NULL;
    b->fhash = NULL;
    return obj;
}

typedef struct ConcatJob {
    ObjParse* P;
    ObjBuild* b;
} ConcatJob;

static void concat_chunk(void* arg, int c) {
    ConcatJob* j = arg;
    ObjChunk* ch = &j->P->chunks[c];
    uint32_t cb = ch->c_base;
    for (uint32_t f = 0; f < ch->nf; f++) {
        j->b->fstart[ch->f_base + f] = cb;
        cb += ch->fsize[f];
    }
    if (ch->nc) memcpy(j->b->corners + ch->c_base, ch->corners, sizeof *ch->corners * ch->nc);
    free(ch->corners);
    free(ch->fsize);
    ch->corners = NULL;
    ch->fsize = NULL;
}

static void obj_fail(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

bool obj_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IomFile file;
    if (!iom_read_file(path, &file)) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível abrir %s."), path);
        return false;
    }
    task_step(0.08f); // read
    int variant = opt->variant; // 0: objects, 1: objects and groups, 2: one object, 3: groups as vertex groups
    // Blocks of lines, parsed in parallel
    int threads = tl_pool_threads();
    int max_chunks = file.size < (1u << 20) ? 1 : (int)(file.size / (1u << 18) < (size_t)threads * 4 ? file.size / (1u << 18) : (size_t)threads * 4);
    if (g_iom_text_blocks > 0) max_chunks = g_iom_text_blocks;
    size_t* starts = malloc(sizeof *starts * (size_t)(max_chunks + 1));
    ObjParse P;
    memset(&P, 0, sizeof P);
    P.data = file.data;
    bool ok = starts != NULL;
    if (ok) {
        P.nchunks = iom_split_lines(file.data, file.size, max_chunks, true, starts);
        P.chunks = calloc((size_t)P.nchunks, sizeof *P.chunks);
        ok = P.chunks != NULL;
    }
    if (ok) {
        for (int c = 0; c < P.nchunks; c++) {
            P.chunks[c].begin = starts[c];
            P.chunks[c].end = starts[c + 1];
        }
        tl_parallel_for(P.nchunks, obj_count, &P);
        task_step(0.15f); // counted
    }
    uint32_t nv = 0, nvt = 0, nvn = 0;
    if (ok) {
        for (int c = 0; c < P.nchunks; c++) {
            P.chunks[c].v_base = nv;
            P.chunks[c].vt_base = nvt;
            P.chunks[c].vn_base = nvn;
            nv += P.chunks[c].nv;
            nvt += P.chunks[c].nvt;
            nvn += P.chunks[c].nvn;
        }
        P.pos = malloc(sizeof *P.pos * (nv ? nv : 1));
        P.uv = malloc(sizeof *P.uv * (nvt ? nvt : 1));
        P.nrm = malloc(sizeof *P.nrm * (nvn ? nvn : 1));
        ok = P.pos && P.uv && P.nrm;
    }
    if (ok) {
        tl_parallel_for(P.nchunks, obj_parse, &P);
        task_step(0.3f); // parsed
        for (int c = 0; c < P.nchunks; c++) ok &= !P.chunks[c].fail && !P.chunks[c].strings.fail;
    }
    ObjBuild b;
    memset(&b, 0, sizeof b);
    b.P = &P;
    b.nv = nv;
    b.nvt = nvt;
    b.nvn = nvn;
    uint32_t colors = 0, edges = 0, points = 0, curves = 0;
    if (ok) {
        for (int c = 0; c < P.nchunks; c++) {
            ObjChunk* ch = &P.chunks[c];
            ch->f_base = b.nf;
            ch->c_base = b.nc;
            b.nf += ch->nf;
            b.nc += ch->nc;
            colors += ch->colors;
            edges += ch->edges;
            points += ch->points;
            curves += ch->curves;
        }
        b.fstart = malloc(sizeof *b.fstart * ((size_t)b.nf + 1));
        b.corners = malloc(sizeof *b.corners * (b.nc ? b.nc : 1));
        b.fslot = calloc(b.nf ? b.nf : 1, 1);
        b.fsmooth = calloc(b.nf ? b.nf : 1, 1);
        b.vmap = malloc(sizeof *b.vmap * (nv ? nv : 1));
        if (variant == 3) b.fgroup = malloc(sizeof *b.fgroup * (b.nf ? b.nf : 1));
        ok = b.fstart && b.corners && b.fslot && b.fsmooth && b.vmap && (variant != 3 || b.fgroup);
    }
    if (ok) {
        ConcatJob cj = { &P, &b };
        tl_parallel_for(P.nchunks, concat_chunk, &cj);
        b.fstart[b.nf] = b.nc;
        memset(b.vmap, 0xff, sizeof *b.vmap * nv);
        if (b.fgroup) memset(b.fgroup, 0xff, sizeof *b.fgroup * b.nf);
    }
    task_step(0.35f); // read and parsed
    // The statements in order: objects, groups, materials, smooth groups, libraries
    char stem[TL_NAME_LEN];
    iom_file_stem(path, stem, sizeof stem);
    ObjGeom* geoms = NULL;
    int ngeom = 0, gcap = 0;
    NameTable mats = { 0 }, groups = { 0 }, libs = { 0 };
    ObjStats st;
    memset(&st, 0, sizeof st);
    if (ok) {
        gcap = 16;
        geoms = calloc((size_t)gcap, sizeof *geoms);
        ok = geoms != NULL;
        if (ok) {
            ngeom = 1;
            snprintf(geoms[0].name, sizeof geoms[0].name, "%s", stem);
        }
    }
    int cur_mat = -1, cur_group = -1, smooth = 0;
    int cur_slot = -1; // slot of cur_mat in the current geometry (-1: not looked up yet)
    uint32_t pos = 0;
    for (int c = 0; ok && c < P.nchunks; c++) {
        ObjChunk* ch = &P.chunks[c];
        for (uint32_t e = 0; e <= ch->nev && ok; e++) {
            uint32_t upto = ch->f_base + (e < ch->nev ? ch->ev[e].face : ch->nf);
            if (upto > pos) { // faces with the current state
                ObjGeom* g = &geoms[ngeom - 1];
                if (cur_slot < 0 && cur_mat >= 0) {
                    for (int k = 0; k < g->mat_count && cur_slot < 0; k++)
                        if (g->mats[k] == cur_mat) cur_slot = k;
                    if (cur_slot < 0) {
                        if (g->mat_count < TL_MAX_SLOTS) {
                            g->mats[g->mat_count] = cur_mat;
                            cur_slot = g->mat_count++;
                        } else {
                            cur_slot = TL_MAX_SLOTS - 1;
                            g->mat_overflow = true;
                        }
                    }
                }
                memset(b.fslot + pos, cur_slot < 0 ? 0 : cur_slot, upto - pos);
                memset(b.fsmooth + pos, smooth, upto - pos);
                if (b.fgroup)
                    for (uint32_t f = pos; f < upto; f++) b.fgroup[f] = cur_group < 0 ? 0xffff : (uint16_t)cur_group;
                pos = upto;
                g->f1 = pos;
            }
            if (e == ch->nev) break;
            const ObjEvent* ev = &ch->ev[e];
            const char* name = ch->strings.data + ev->str;
            bool split = (ev->kind == EV_OBJECT && variant != 2) || (ev->kind == EV_GROUP && variant == 1);
            if (split) {
                ObjGeom* g = &geoms[ngeom - 1];
                if (g->f1 > g->f0) { // the current one has faces: a new geometry
                    if (ngeom == gcap) {
                        ObjGeom* n = realloc(geoms, sizeof *n * (size_t)gcap * 2);
                        if (!n) {
                            ok = false;
                            break;
                        }
                        geoms = n;
                        gcap *= 2;
                    }
                    g = &geoms[ngeom++];
                    memset(g, 0, sizeof *g);
                    g->f0 = g->f1 = pos;
                }
                snprintf(g->name, sizeof g->name, "%s", name[0] ? name : stem);
                cur_slot = -1;
            } else if (ev->kind == EV_GROUP && variant == 3) {
                cur_group = name[0] ? name_intern(&groups, name) : -1;
                if (groups.count > 0xfffe) cur_group = -1;
            } else if (ev->kind == EV_USEMTL) {
                cur_mat = name[0] ? name_intern(&mats, name) : -1;
                cur_slot = -1;
                ok = !name[0] || cur_mat >= 0;
            } else if (ev->kind == EV_SMOOTH) {
                smooth = ev->smooth;
            } else if (ev->kind == EV_MTLLIB) {
                if (name[0]) ok = name_intern(&libs, name) >= 0;
            }
        }
    }
    for (int c = 0; c < P.nchunks; c++) {
        free(P.chunks[c].ev);
        iom_buf_free(&P.chunks[c].strings);
    }
    // Materials: the libraries, then one material per name used (in order of first use)
    Scene tmp;
    scene_init_empty(&tmp);
    int* mat_of = NULL;
    MtlStats ms;
    memset(&ms, 0, sizeof ms);
    int missing_libs = 0, missing_mats = 0;
    if (ok) {
        mat_of = malloc(sizeof *mat_of * (size_t)(mats.count + 1));
        ok = mat_of != NULL;
    }
    if (ok) {
        MtlLib lib = { 0 };
        char dir[TL_IMAGE_PATH_LEN];
        io_dirname(path, dir, sizeof dir);
        if (opt->materials)
            for (int i = 0; i < libs.count; i++) {
                // The whole rest of the line is one file name (spaces allowed); else each word is one
                char full[TL_IMAGE_PATH_LEN * 2];
                io_resolve_path(dir, libs.names[i], full, sizeof full);
                if (mtl_read(full, &lib)) continue;
                bool any = false, all = true;
                char* copy = libs.names[i];
                for (char* w = copy; *w;) {
                    while (*w == ' ' || *w == '\t') w++;
                    char* e = w;
                    while (*e && *e != ' ' && *e != '\t') e++;
                    if (e == w) break;
                    char one[TL_IMAGE_PATH_LEN];
                    snprintf(one, sizeof one, "%.*s", (int)(e - w), w);
                    io_resolve_path(dir, one, full, sizeof full);
                    bool r = mtl_read(full, &lib);
                    any |= r;
                    all &= r;
                    w = e;
                }
                if (!any || !all) missing_libs++;
            }
        for (int i = 0; i < mats.count; i++) {
            const MtlMat* mm = opt->materials ? mtl_find(&lib, mats.names[i]) : NULL;
            if (opt->materials && !mm) missing_mats++;
            mat_of[i] = mtl_make_material(&tmp, opt->materials ? mm : NULL, mats.names[i], &ms);
            if (mat_of[i] < 0) ok = false;
        }
        mtl_lib_free(&lib);
    }
    task_step(0.5f);
    // Meshes
    bool oom = !ok;
    uint32_t total_v = 0, total_f = 0;
    for (int i = 0; ok && i < ngeom; i++) {
        task_step(0.5f + 0.4f * (float)i / (float)ngeom);
        int o = build_geometry(&b, &geoms[i], &tmp, opt, mat_of, &groups, &st, &oom);
        if (oom) {
            ok = false;
            break;
        }
        if (o < 0) {
            st.empty_geoms++;
            continue;
        }
        const Mesh* m = &tmp.meshes[tmp.objects[o].mesh];
        total_v += m->vert_count;
        total_f += m->face_count;
        if (geoms[i].mat_overflow) st.slot_overflow++;
    }
    free(starts);
    free(P.chunks);
    free(P.pos);
    free(P.uv);
    free(P.nrm);
    free(b.fstart);
    free(b.corners);
    free(b.fslot);
    free(b.fsmooth);
    free(b.fgroup);
    free(b.vmap);
    free(geoms);
    free(mat_of);
    name_table_free(&mats);
    name_table_free(&groups);
    name_table_free(&libs);
    iom_file_free(&file);
    if (!ok) {
        scene_clear(&tmp);
        obj_fail(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    // Report
    if (st.bad) io_report_warn(rep, TR("%u faces com índices inválidos ignoradas"), st.bad);
    if (st.fixed) io_report_warn(rep, TR("%u faces com vértices repetidos corrigidas"), st.fixed);
    if (st.dup) io_report_warn(rep, TR("%u faces duplicadas removidas"), st.dup);
    if (edges) io_report_warn(rep, TR("%u arestas soltas (l) ignoradas: o Tlender não guarda arestas sem face"), edges);
    if (points) io_report_warn(rep, TR("%u pontos (p) ignorados"), points);
    if (curves) io_report_warn(rep, TR("%u curvas e superfícies ignoradas"), curves);
    if (colors) io_report_warn(rep, TR("Cores por vértice ignoradas (%u vértices): o Tlender não guarda cores de vértice"), colors);
    if (st.empty_geoms && (edges || points))
        io_report_warn(rep, TR("%u objetos sem faces ignorados"), st.empty_geoms);
    if (st.slot_overflow) io_report_warn(rep, TR("%u objetos com mais de %d materiais: os outros vão para o último slot"), st.slot_overflow, TL_MAX_SLOTS);
    if (missing_libs) io_report_warn(rep, TR("%d bibliotecas de materiais (.mtl) não encontradas"), missing_libs);
    if (missing_mats) io_report_warn(rep, TR("%d materiais sem definição no .mtl (criados com o padrão)"), missing_mats);
    if (ms.missing_images) io_report_warn(rep, TR("%d imagens não encontradas"), ms.missing_images);
    if (ms.specular_maps || ms.sheen_maps || ms.ignored_maps)
        io_report_warn(rep, TR("%d mapas de textura sem equivalente ignorados (map_Ks, map_Ps, map_Ka, disp)"),
                       ms.specular_maps + ms.sheen_maps + ms.ignored_maps);
    if (ms.sphere_maps) io_report_warn(rep, TR("Projeção esférica de textura (-type sphere) lida como UV"));
    bool done = io_import_finish(s, &tmp, opt, rep, err, err_cap);
    rep->vertices = (int)total_v;
    rep->faces = (int)total_f;
    rep->seconds = tl_time_seconds() - t0;
    return done;
}

static void obj_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    imp->forward = exp->forward = IO_AXIS_NEG_Z; // Blender's OBJ defaults
    imp->up = exp->up = IO_AXIS_Y;
    exp->apply_deform = true;
    exp->animation = false;
}

static const char* const k_obj_import_variants[] = { N_("Separar por objeto (o)"), N_("Separar por objeto e grupo (o, g)"),
                                                     N_("Um objeto só"), N_("Grupos como grupos de vértices") };
static const char* const k_obj_export_variants[] = { N_("Materiais padrão (Ns, Ka)"), N_("Materiais PBR (Pr, Pm...)") };

const IoFormat g_io_obj = {
    IO_FMT_OBJ, IO_CAT_DEFAULT, "Wavefront (.obj)", "obj", N_("Malhas com UVs, materiais (.mtl) e texturas; o formato de troca mais comum"),
    true, true,
    obj_import_file, obj_export_file,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_MATERIALS | IO_OPT_NORMALS | IO_OPT_VARIANT,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_MATERIALS | IO_OPT_APPLY_DEFORM |
        IO_OPT_NORMALS | IO_OPT_UVS | IO_OPT_TRIANGULATE | IO_OPT_PATH_MODE | IO_OPT_VARIANT | IO_OPT_ANIMATION |
        IO_OPT_FRAME_RANGE,
    k_obj_import_variants, 4, k_obj_export_variants, 2, obj_defaults,
};
