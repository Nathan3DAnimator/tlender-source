// Undo snapshots of meshes in shared blocks (see mesh_undo.h).
#include "mesh_undo.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "sculpt.h"
#include "sculpt_layers.h"
#include "shapekey.h"
#include "skin_layers.h"
#include "mesh_attr.h"

#define SNAP_CHUNK ((size_t)64 << 10) // block size: a step that moves few vertices copies few of them
#define SNAP_TASK 32                  // blocks per pool task

typedef struct SnapChunk {
    volatile int32_t refs;
    uint32_t size;
    uint8_t data[];
} SnapChunk;

typedef struct SnapArray {
    bool present;      // the mesh had the array (NULL pointers stay NULL)
    size_t bytes;
    uint32_t nchunks;
    SnapChunk** chunks;
} SnapArray;

// The editable arrays: the mesh's count they follow, element size, where the pointer is, what a change means.
enum { DOM_VERT, DOM_LOOP, DOM_FACE, DOM_EDGE, DOM_LOOSE, DOM_PICK, DOM_COUNT };
typedef struct SnapField {
    int domain;
    size_t elem;
    size_t offset;
    int change;
} SnapField;

static const SnapField SNAP_FIELDS[] = {
    { DOM_VERT, sizeof(vec3), offsetof(Mesh, co), MESH_SNAP_POSITIONS },
    { DOM_VERT, sizeof(bool), offsetof(Mesh, vsel), MESH_SNAP_SELECTION },
    { DOM_LOOP, sizeof(uint32_t), offsetof(Mesh, loops), MESH_SNAP_TOPOLOGY },
    { DOM_LOOP, sizeof(float) * 2, offsetof(Mesh, uv), MESH_SNAP_UV },
    { DOM_LOOP, sizeof(uint8_t), offsetof(Mesh, lflag), MESH_SNAP_UV },
    { DOM_FACE, sizeof(uint32_t), offsetof(Mesh, face_start), MESH_SNAP_TOPOLOGY },
    { DOM_FACE, sizeof(uint32_t), offsetof(Mesh, face_size), MESH_SNAP_TOPOLOGY },
    { DOM_FACE, sizeof(uint16_t), offsetof(Mesh, face_mat), MESH_SNAP_OTHER },
    { DOM_FACE, sizeof(uint16_t), offsetof(Mesh, face_pick), MESH_SNAP_OTHER },
    { DOM_FACE, sizeof(uint8_t), offsetof(Mesh, fflag), MESH_SNAP_SHADING },
    { DOM_EDGE, sizeof(uint8_t), offsetof(Mesh, eflag), MESH_SNAP_OTHER }, // seams; sharp edges: shading (below)
    { DOM_LOOSE, sizeof(uint32_t) * 2, offsetof(Mesh, loose), MESH_SNAP_TOPOLOGY },
    { DOM_PICK, TL_VGROUP_NAME_LEN, offsetof(Mesh, pick_names), MESH_SNAP_OTHER },
    // edge crease and bevel weight (NULL: all 0); like eflag they number the edges, so they go back after a rebuild
    { DOM_EDGE, sizeof(float), offsetof(Mesh, ecrease), MESH_SNAP_SHADING },
    { DOM_EDGE, sizeof(float), offsetof(Mesh, ebweight), MESH_SNAP_SHADING },
};
#define SNAP_NFIELDS ((int)(sizeof SNAP_FIELDS / sizeof SNAP_FIELDS[0]))
#define SNAP_EFLAG 10 // index of eflag in SNAP_FIELDS
#define SNAP_CO 0
#define SNAP_CREASE 13 // ...and of ecrease, ebweight after it
_Static_assert(SNAP_CREASE + 2 == sizeof SNAP_FIELDS / sizeof SNAP_FIELDS[0], "ecrease and ebweight are the last two fields");
// After the fields and the vertex groups: the sculpt mask (per vertex), face sets and hidden faces (per face)
#define SNAP_SCULPT 3

struct MeshSnap {
    uint32_t counts[DOM_COUNT];
    int refcount;
    bool no_uv, auto_smooth;
    char uv_name[TL_VGROUP_NAME_LEN];
    float auto_smooth_angle;
    MeshWeightedNormal wn;
    int vgroup_count, vgroup_active;
    char (*vgroup_names)[TL_VGROUP_NAME_LEN];
    int narrays; // SNAP_NFIELDS + one per vertex group + SNAP_SCULPT
    SnapArray* arrays;
    bool has_sd;          // the mesh's sculpt settings (Mesh.sd without its arrays) and its multires levels
    MeshSculptData sdv;
    struct Multires* mr;
    struct SculptLayers* layers; // I30: the sculpt layers by reference (copied on write)
    struct SnapAttrs* attrs; // the named attributes (mesh_attr.h), shared with the previous snapshot when equal
    struct SnapSkin* skin;   // the skin layers and locks, shared with the previous snapshot of the same revision
    struct ShapeKeys* keys;  // the shape keys (shapekeys_copy: the offsets are shared, copy on write), NULL: none
    uint64_t keys_hash;      // what the keys were when captured (values, offsets, list), to tell a restore that changes them
    size_t keys_bytes;       // the keys' own part (the list and its entries; the shared offsets are not counted)
};

// A copy of a mesh's attributes, shared by the snapshots that saw the same ones
// The skin layers and locks (skin_layers.h), shared between snapshots of the same revision
typedef struct SnapSkin {
    int refs;
    SkinLayers* sl;
} SnapSkin;

static void snap_skin_release(SnapSkin* ss) {
    if (ss && --ss->refs == 0) {
        skin_free(ss->sl);
        free(ss);
    }
}

typedef struct SnapAttrs {
    int refs;
    MeshAttrs* a;
    size_t bytes; // counted in g_snap_bytes (the undo's memory limit sees the attributes too)
} SnapAttrs;

static size_t g_snap_bytes = 0; // changed on the calling thread only (the workers count their own)

static void snap_attrs_release(SnapAttrs* sa) {
    if (sa && --sa->refs == 0) {
        g_snap_bytes -= sa->bytes;
        mesh_attrs_free(sa->a);
        free(sa);
    }
}

static size_t attrs_bytes(const MeshAttrs* a) {
    size_t b = sizeof *a + sizeof *a->items * (size_t)(a->count > 0 ? a->count : 0);
    for (int i = 0; a->items && i < a->count; i++) b += sizeof(float) * (size_t)a->items[i].count * a->items[i].comps;
    return b;
}

// The mesh's attributes as the snapshot has them (stale ones left out by the copy's counts)
static int snap_restore_attrs(Mesh* m, const struct MeshSnap* s);
static int snap_restore_skin(Mesh* m, const struct MeshSnap* s);
static int snap_restore_keys(Mesh* m, const struct MeshSnap* s);
static uint64_t snap_keys_hash(const ShapeKeys* sk);

size_t mesh_snap_memory(void) { return g_snap_bytes; }

static uint32_t domain_count(const Mesh* m, int d) {
    switch (d) {
    case DOM_VERT: return m->vert_count;
    case DOM_LOOP: return m->loop_count;
    case DOM_FACE: return m->face_count;
    case DOM_EDGE: return m->edge_count;
    case DOM_LOOSE: return m->loose_count;
    default: return (uint32_t)(m->pick_name_count > 0 ? m->pick_name_count : 0);
    }
}

// The array a of the mesh: its pointer (vertex groups after the fields) and element size.
// The element size and domain of array a of a snapshot or mesh with `vgroups` vertex groups
static void snap_meta(int a, int vgroups, size_t* elem, int* domain) {
    if (a < SNAP_NFIELDS) {
        *elem = SNAP_FIELDS[a].elem;
        *domain = SNAP_FIELDS[a].domain;
        return;
    }
    if (a < SNAP_NFIELDS + vgroups) {
        *elem = sizeof(float);
        *domain = DOM_VERT;
        return;
    }
    int k = a - SNAP_NFIELDS - vgroups;
    *elem = k == 2 ? 1 : 4;
    *domain = k >= 1 ? DOM_FACE : DOM_VERT;
}

static void* array_ptr(const Mesh* m, int a, size_t* elem, int* domain) {
    snap_meta(a, m->vgroup_count, elem, domain);
    if (a < SNAP_NFIELDS) return *(void* const*)((const char*)m + SNAP_FIELDS[a].offset);
    if (a < SNAP_NFIELDS + m->vgroup_count) return m->vgroups[a - SNAP_NFIELDS].w;
    int k = a - SNAP_NFIELDS - m->vgroup_count;
    return k == 0 ? (void*)sculpt_mask(m) : k == 1 ? (void*)sculpt_fsets(m) : (void*)sculpt_hide(m);
}

static void chunk_release(SnapChunk* c) {
    if (c && tl_atomic_add(&c->refs, -1) == 0) {
        g_snap_bytes -= c->size;
        free(c);
    }
}

void mesh_snap_free(MeshSnap* s) {
    if (!s) return;
    for (int a = 0; a < s->narrays; a++) {
        for (uint32_t k = 0; k < s->arrays[a].nchunks; k++) chunk_release(s->arrays[a].chunks[k]);
        free(s->arrays[a].chunks);
    }
    free(s->arrays);
    free(s->vgroup_names);
    snap_attrs_release(s->attrs);
    snap_skin_release(s->skin);
    shapekeys_free(s->keys);
    g_snap_bytes -= s->keys_bytes;
    multires_free(s->mr);
    sculpt_layers_unref(s->layers);
    free(s);
}

size_t mesh_snap_own_bytes(const MeshSnap* s) {
    size_t b = 0;
    for (int a = 0; s && a < s->narrays; a++)
        for (uint32_t k = 0; k < s->arrays[a].nchunks; k++)
            if (s->arrays[a].chunks[k] && tl_atomic_load(&s->arrays[a].chunks[k]->refs) == 1) b += s->arrays[a].chunks[k]->size;
    return b;
}

// --- capture ---

typedef struct SnapJob {
    int array;
    uint32_t chunk;
} SnapJob;

typedef struct CaptureWork {
    const Mesh* m;
    MeshSnap* s;
    const MeshSnap* prev;
    const int* prev_array; // the prev array matching each array, -1
    SnapJob* jobs;
    uint32_t njobs;
    size_t* bytes; // per task
    volatile int32_t fail;
} CaptureWork;

static void capture_task(void* arg, int t) {
    CaptureWork* w = arg;
    size_t made = 0;
    uint32_t j0 = (uint32_t)t * SNAP_TASK, j1 = j0 + SNAP_TASK < w->njobs ? j0 + SNAP_TASK : w->njobs;
    for (uint32_t j = j0; j < j1; j++) {
        int a = w->jobs[j].array;
        uint32_t k = w->jobs[j].chunk;
        SnapArray* sa = &w->s->arrays[a];
        size_t elem;
        int dom;
        const uint8_t* src = array_ptr(w->m, a, &elem, &dom);
        size_t off = (size_t)k * SNAP_CHUNK, size = sa->bytes - off < SNAP_CHUNK ? sa->bytes - off : SNAP_CHUNK;
        int pa = w->prev_array[a];
        SnapChunk* cand = pa >= 0 && k < w->prev->arrays[pa].nchunks ? w->prev->arrays[pa].chunks[k] : NULL;
        if (cand && cand->size == size && memcmp(cand->data, src + off, size) == 0) {
            tl_atomic_add(&cand->refs, 1);
            sa->chunks[k] = cand;
            continue;
        }
        SnapChunk* c = malloc(sizeof *c + size);
        if (!c) {
            tl_atomic_store(&w->fail, 1);
            continue;
        }
        c->refs = 1;
        c->size = (uint32_t)size;
        memcpy(c->data, src + off, size);
        sa->chunks[k] = c;
        made += size;
    }
    w->bytes[t] = made;
}

MeshSnap* mesh_snap_capture(const Mesh* m, const MeshSnap* prev) {
    MeshSnap* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    for (int d = 0; d < DOM_COUNT; d++) s->counts[d] = domain_count(m, d);
    s->refcount = m->refcount;
    s->no_uv = m->no_uv;
    s->auto_smooth = m->auto_smooth;
    memcpy(s->uv_name, m->uv_name, sizeof s->uv_name);
    s->auto_smooth_angle = m->auto_smooth_angle;
    s->wn = m->wn;
    s->vgroup_count = m->vgroup_count;
    s->vgroup_active = m->vgroup_active;
    s->narrays = SNAP_NFIELDS + m->vgroup_count + SNAP_SCULPT;
    if (m->sd) {
        s->has_sd = true;
        s->sdv = *m->sd;
        s->sdv.mask = NULL, s->sdv.fset = NULL, s->sdv.hide = NULL;
        s->sdv.mask_n = s->sdv.fset_n = s->sdv.hide_n = s->sdv.mask_cap = s->sdv.fset_cap = s->sdv.hide_cap = 0;
        s->sdv.mr = NULL;
        s->sdv.layers = NULL;
        s->mr = multires_ref(m->sd->mr);
        s->layers = sculpt_layers_ref(m->sd->layers);
    }
    if (m->attrs && m->attrs->count) {
        if (prev && prev->attrs && mesh_attrs_equal(prev->attrs->a, m->attrs)) {
            s->attrs = prev->attrs;
            s->attrs->refs++;
        } else if ((s->attrs = calloc(1, sizeof *s->attrs)) != NULL) {
            s->attrs->refs = 1;
            if ((s->attrs->a = mesh_attrs_copy(m->attrs)) != NULL) {
                s->attrs->bytes = attrs_bytes(s->attrs->a);
                g_snap_bytes += s->attrs->bytes;
            }
        }
        if (!s->attrs || !s->attrs->a) { // without memory: no snapshot (never one missing the attributes)
            mesh_snap_free(s);
            return NULL;
        }
    }
    if (m->sk) { // the keys: an undo step costs one small struct per key
        if (!shapekeys_copy(&s->keys, m->sk) || !s->keys) {
            s->keys = NULL;
            mesh_snap_free(s);
            return NULL;
        }
        s->keys_hash = snap_keys_hash(m->sk);
        s->keys_bytes = sizeof *s->keys + sizeof *s->keys->keys * (size_t)(s->keys->count > 0 ? s->keys->count : 0);
        g_snap_bytes += s->keys_bytes;
    }
    if (m->skl) {
        if (prev && prev->skin && prev->skin->sl && prev->skin->sl->revision == m->skl->revision) {
            s->skin = prev->skin;
            s->skin->refs++;
        } else if ((s->skin = calloc(1, sizeof *s->skin)) != NULL) {
            s->skin->refs = 1;
            s->skin->sl = skin_copy(m->skl);
        }
        if (!s->skin || !s->skin->sl) {
            mesh_snap_free(s);
            return NULL;
        }
    }
    s->arrays = calloc((size_t)s->narrays, sizeof *s->arrays);
    s->vgroup_names = calloc(m->vgroup_count ? (size_t)m->vgroup_count : 1, sizeof *s->vgroup_names);
    int* prev_array = malloc(sizeof *prev_array * (size_t)s->narrays);
    if (!s->arrays || !s->vgroup_names || !prev_array) {
        free(prev_array);
        mesh_snap_free(s);
        return NULL;
    }
    for (int g = 0; g < m->vgroup_count; g++) memcpy(s->vgroup_names[g], m->vgroups[g].name, sizeof s->vgroup_names[g]);
    uint32_t njobs = 0;
    for (int a = 0; a < s->narrays; a++) {
        size_t elem;
        int dom;
        const void* p = array_ptr(m, a, &elem, &dom);
        SnapArray* sa = &s->arrays[a];
        sa->present = p != NULL;
        sa->bytes = p ? elem * s->counts[dom] : 0;
        sa->nchunks = (uint32_t)((sa->bytes + SNAP_CHUNK - 1) / SNAP_CHUNK);
        sa->chunks = calloc(sa->nchunks ? sa->nchunks : 1, sizeof *sa->chunks);
        if (!sa->chunks) {
            free(prev_array);
            mesh_snap_free(s);
            return NULL;
        }
        njobs += sa->nchunks;
        // The same array in the previous snapshot (a vertex group by its place and name)
        prev_array[a] = -1;
        if (a >= SNAP_NFIELDS + m->vgroup_count) { // the sculpt arrays: after the previous snapshot's own groups
            int pa = prev ? SNAP_NFIELDS + prev->vgroup_count + (a - SNAP_NFIELDS - m->vgroup_count) : -1;
            if (prev && pa < prev->narrays && prev->arrays[pa].present) prev_array[a] = pa;
        } else if (prev && a < prev->narrays && prev->arrays[a].present &&
                   (a < SNAP_NFIELDS || (a - SNAP_NFIELDS < prev->vgroup_count &&
                                         strcmp(prev->vgroup_names[a - SNAP_NFIELDS], m->vgroups[a - SNAP_NFIELDS].name) == 0)))
            prev_array[a] = a;
    }
    CaptureWork w = { m, s, prev, prev_array, malloc(sizeof(SnapJob) * (njobs ? njobs : 1)), njobs, NULL, 0 };
    int tasks = (int)((njobs + SNAP_TASK - 1) / SNAP_TASK);
    w.bytes = calloc(tasks ? (size_t)tasks : 1, sizeof *w.bytes);
    if (!w.jobs || !w.bytes) {
        free(w.jobs);
        free(w.bytes);
        free(prev_array);
        mesh_snap_free(s);
        return NULL;
    }
    for (int a = 0, j = 0; a < s->narrays; a++)
        for (uint32_t k = 0; k < s->arrays[a].nchunks; k++) w.jobs[j++] = (SnapJob){ a, k };
    if (tasks > 1) tl_parallel_for(tasks, capture_task, &w);
    else if (tasks) capture_task(&w, 0);
    for (int t = 0; t < tasks; t++) g_snap_bytes += w.bytes[t];
    free(w.jobs);
    free(w.bytes);
    free(prev_array);
    if (w.fail) {
        mesh_snap_free(s);
        return NULL;
    }
    return s;
}

// --- restore ---

typedef struct RestoreWork {
    Mesh* m;
    const MeshSnap* s;
    SnapJob* jobs;
    uint32_t njobs;
    volatile int32_t* changed; // per array
    uint8_t* co_chunks;        // the position blocks that changed
    volatile int32_t sharp;    // a sharp edge flag changed
} RestoreWork;

static void restore_task(void* arg, int t) {
    RestoreWork* w = arg;
    uint32_t j0 = (uint32_t)t * SNAP_TASK, j1 = j0 + SNAP_TASK < w->njobs ? j0 + SNAP_TASK : w->njobs;
    for (uint32_t j = j0; j < j1; j++) {
        int a = w->jobs[j].array;
        uint32_t k = w->jobs[j].chunk;
        size_t elem;
        int dom;
        uint8_t* dst = array_ptr(w->m, a, &elem, &dom);
        const SnapChunk* c = w->s->arrays[a].chunks[k];
        uint8_t* p = dst + (size_t)k * SNAP_CHUNK;
        if (memcmp(p, c->data, c->size) == 0) continue;
        if (a == SNAP_EFLAG)
            for (uint32_t i = 0; i < c->size; i++)
                if ((p[i] ^ c->data[i]) & MESH_EDGE_SHARP) tl_atomic_store(&w->sharp, 1);
        memcpy(p, c->data, c->size);
        tl_atomic_store(&w->changed[a], 1);
        if (a == SNAP_CO) w->co_chunks[k] = 1;
    }
}

// The sculpt settings and multires levels back (arrays: the restored mask / face sets / hidden faces, when given)
static void snap_restore_sd(Mesh* m, const MeshSnap* s, void* const* arrays) {
    if (!s->has_sd && !m->sd) return;
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd) return;
    if (s->has_sd) {
        float* mask = sd->mask;
        int32_t* fset = sd->fset;
        uint8_t* hide = sd->hide;
        uint32_t mn = sd->mask_n, mc = sd->mask_cap, fn = sd->fset_n, fc = sd->fset_cap, hn = sd->hide_n, hc = sd->hide_cap;
        struct Multires* mr = sd->mr;
        struct SculptLayers* layers = sd->layers;
        *sd = s->sdv;
        sd->layers = layers;
        sd->mask = mask, sd->mask_n = mn, sd->mask_cap = mc;
        sd->fset = fset, sd->fset_n = fn, sd->fset_cap = fc;
        sd->hide = hide, sd->hide_n = hn, sd->hide_cap = hc;
        sd->mr = mr;
    }
    if (sd->mr != s->mr) {
        multires_free(sd->mr);
        sd->mr = multires_ref(s->mr);
    }
    if (sd->layers != s->layers) { // I30
        sculpt_layers_unref(sd->layers);
        sd->layers = sculpt_layers_ref(s->layers);
    }
    if (arrays) {
        uint32_t counts[SNAP_SCULPT] = { s->counts[DOM_VERT], s->counts[DOM_FACE], s->counts[DOM_FACE] };
        void** slots[SNAP_SCULPT] = { (void**)&sd->mask, (void**)&sd->fset, (void**)&sd->hide };
        uint32_t* ns[SNAP_SCULPT] = { &sd->mask_n, &sd->fset_n, &sd->hide_n };
        uint32_t* cs[SNAP_SCULPT] = { &sd->mask_cap, &sd->fset_cap, &sd->hide_cap };
        for (int k = 0; k < SNAP_SCULPT; k++) {
            free(*slots[k]);
            *slots[k] = arrays[k];
            *ns[k] = *cs[k] = arrays[k] ? counts[k] : 0;
        }
    }
    sd->revision++;
}

// The counts and arrays differ (or m is empty): new arrays with the snapshot's contents, then a rebuild.
static int restore_whole(Mesh* m, const MeshSnap* s) {
    void* arrays[SNAP_NFIELDS];
    float** weights = calloc(s->vgroup_count ? (size_t)s->vgroup_count : 1, sizeof *weights);
    bool ok = weights != NULL;
    void* sculpt[SNAP_SCULPT] = { NULL, NULL, NULL };
    for (int a = 0; a < s->narrays; a++) {
        size_t elem;
        int dom;
        snap_meta(a, s->vgroup_count, &elem, &dom);
        const SnapArray* sa = &s->arrays[a];
        void* p = NULL;
        if (sa->present && ok) {
            size_t n = elem * (s->counts[dom] ? s->counts[dom] : 1);
            p = malloc(n);
            if (!p) ok = false;
            for (uint32_t k = 0; p && k < sa->nchunks; k++)
                memcpy((uint8_t*)p + (size_t)k * SNAP_CHUNK, sa->chunks[k]->data, sa->chunks[k]->size);
        }
        if (a < SNAP_NFIELDS) arrays[a] = p;
        else if (a < SNAP_NFIELDS + s->vgroup_count) {
            if (weights) weights[a - SNAP_NFIELDS] = p;
        } else {
            sculpt[a - SNAP_NFIELDS - s->vgroup_count] = p;
        }
    }
    if (!ok) {
        for (int k = 0; k < SNAP_SCULPT; k++) free(sculpt[k]);
        for (int a = 0; a < SNAP_NFIELDS; a++) free(arrays[a]);
        for (int g = 0; weights && g < s->vgroup_count; g++) free(weights[g]);
        free(weights);
        return -1;
    }
    // The eflag goes back after the rebuild (it numbers the edges): keep it aside
    uint8_t* eflag = arrays[SNAP_EFLAG];
    arrays[SNAP_EFLAG] = NULL;
    float* values[2] = { arrays[SNAP_CREASE], arrays[SNAP_CREASE + 1] };
    arrays[SNAP_CREASE] = arrays[SNAP_CREASE + 1] = NULL; // the rebuild must not map them through the old edges
    for (int a = 0; a < SNAP_NFIELDS; a++) {
        if (a == SNAP_EFLAG) continue;
        void** slot = (void**)((char*)m + SNAP_FIELDS[a].offset);
        free(*slot);
        *slot = arrays[a];
    }
    for (int g = 0; g < m->vgroup_count; g++) free(m->vgroups[g].w);
    free(m->vgroups);
    m->vgroups = NULL;
    m->vgroup_count = m->vgroup_cap = 0;
    if (s->vgroup_count) {
        m->vgroups = calloc((size_t)s->vgroup_count, sizeof *m->vgroups);
        if (m->vgroups) {
            for (int g = 0; g < s->vgroup_count; g++) {
                memcpy(m->vgroups[g].name, s->vgroup_names[g], sizeof m->vgroups[g].name);
                m->vgroups[g].w = weights[g];
                weights[g] = NULL;
            }
            m->vgroup_count = m->vgroup_cap = s->vgroup_count;
        }
    }
    for (int g = 0; g < s->vgroup_count; g++) free(weights[g]);
    free(weights);
    m->vert_count = s->counts[DOM_VERT];
    m->loop_count = s->counts[DOM_LOOP];
    m->face_count = s->counts[DOM_FACE];
    m->loose_count = s->counts[DOM_LOOSE];
    // The capacities are the counts: an array the snapshot did not have (an empty mesh never allocated it) stays
    // NULL, and a capacity of 1 over it made the next mesh_add_vert / mesh_add_face write through NULL (the crash of
    // the retopology tools after undoing back to the new, empty retopo mesh)
    m->vert_cap = m->vert_count;
    m->loop_cap = m->loop_count;
    m->face_cap = m->face_count;
    m->loose_cap = m->loose_count;
    m->pick_name_count = (int)s->counts[DOM_PICK];
    m->vgroup_active = s->vgroup_active;
    m->no_uv = s->no_uv;
    memcpy(m->uv_name, s->uv_name, sizeof m->uv_name);
    m->auto_smooth = s->auto_smooth;
    m->auto_smooth_angle = s->auto_smooth_angle;
    m->wn = s->wn;
    m->refcount = s->refcount;
    m->shade_revision++;
    m->uv_revision++;
    m->pick_revision++;
    m->weight_revision++;
    snap_restore_sd(m, s, sculpt);
    snap_restore_attrs(m, s);
    snap_restore_skin(m, s);
    snap_restore_keys(m, s);
    mesh_rebuild(m);
    if (m->edge_count == s->counts[DOM_EDGE]) {
        m->ecrease = values[0];
        m->ebweight = values[1];
    } else {
        free(values[0]);
        free(values[1]);
    }
    if (eflag && m->edge_count == s->counts[DOM_EDGE]) {
        bool sharp = false;
        for (uint32_t e = 0; e < m->edge_count && !sharp; e++) sharp = ((m->eflag[e] ^ eflag[e]) & MESH_EDGE_SHARP) != 0;
        memcpy(m->eflag, eflag, m->edge_count);
        if (sharp) mesh_shading_changed(m);
    }
    free(eflag);
    m->overlay_dirty = true;
    return MESH_SNAP_POSITIONS | MESH_SNAP_TOPOLOGY | MESH_SNAP_SHADING | MESH_SNAP_SELECTION | MESH_SNAP_UV |
           MESH_SNAP_WEIGHTS | MESH_SNAP_OTHER;
}

int mesh_snap_restore_ex(Mesh* m, const MeshSnap* s, uint8_t** co_chunks, uint32_t* chunk_verts) {
    if (co_chunks) *co_chunks = NULL; // NULL also when everything was restored (rebuild)
    bool same = m->used && m->rverts && m->vgroup_count == s->vgroup_count;
    for (int d = 0; d < DOM_COUNT && same; d++) same = domain_count(m, d) == s->counts[d];
    int first_sculpt = SNAP_NFIELDS + s->vgroup_count;
    for (int a = 0; a < first_sculpt && same; a++) {
        if (a == SNAP_CREASE || a == SNAP_CREASE + 1) continue; // made or dropped below, without a rebuild
        size_t elem;
        int dom;
        same = (array_ptr(m, a, &elem, &dom) != NULL) == s->arrays[a].present;
        if (same && a >= SNAP_NFIELDS) same = strcmp(m->vgroups[a - SNAP_NFIELDS].name, s->vgroup_names[a - SNAP_NFIELDS]) == 0;
    }
    if (!same) return restore_whole(m, s);
    bool values_dropped = false;
    for (int k = 0; k < 2; k++) {
        float** slot = k ? &m->ebweight : &m->ecrease;
        bool want = s->arrays[SNAP_CREASE + k].present;
        if (want && !*slot && !mesh_edge_values(m, k == 0)) return -1;
        if (!want && *slot) {
            free(*slot);
            *slot = NULL;
            values_dropped = true;
        }
    }
    // the sculpt arrays: made (zeros) when the snapshot has one the mesh lacks, dropped in the other case
    bool sculpt_presence = false;
    for (int k = 0; k < SNAP_SCULPT && first_sculpt + k < s->narrays; k++) {
        size_t elem;
        int dom;
        bool has = array_ptr(m, first_sculpt + k, &elem, &dom) != NULL, want = s->arrays[first_sculpt + k].present;
        if (has == want) continue;
        sculpt_presence = true;
        if (want) {
            if (k == 0 ? !sculpt_mask_ensure(m) : k == 1 ? !sculpt_fsets_ensure(m) : !sculpt_hide_ensure(m)) return -1;
        } else if (m->sd) {
            if (k == 0) m->sd->mask_n = 0;
            else if (k == 1) m->sd->fset_n = 0;
            else m->sd->hide_n = 0;
        }
    }

    uint32_t njobs = 0;
    for (int a = 0; a < s->narrays; a++) njobs += s->arrays[a].nchunks;
    RestoreWork w = { m, s, malloc(sizeof(SnapJob) * (njobs ? njobs : 1)), njobs,
                      calloc((size_t)s->narrays, sizeof(int32_t)), calloc(s->arrays[SNAP_CO].nchunks + 1, 1), 0 };
    if (!w.jobs || !w.changed || !w.co_chunks) {
        free(w.jobs);
        free((void*)w.changed);
        free(w.co_chunks);
        return -1;
    }
    for (int a = 0, j = 0; a < s->narrays; a++)
        for (uint32_t k = 0; k < s->arrays[a].nchunks; k++) w.jobs[j++] = (SnapJob){ a, k };
    int tasks = (int)((njobs + SNAP_TASK - 1) / SNAP_TASK);
    if (tasks > 1) tl_parallel_for(tasks, restore_task, &w);
    else if (tasks) restore_task(&w, 0);

    int changed = 0;
    for (int a = 0; a < first_sculpt; a++)
        if (w.changed[a]) changed |= a < SNAP_NFIELDS ? SNAP_FIELDS[a].change : MESH_SNAP_WEIGHTS;
    if (sculpt_presence) changed |= MESH_SNAP_OTHER;
    if (values_dropped) changed |= MESH_SNAP_SHADING;
    if (w.sharp) changed |= MESH_SNAP_SHADING;
    if (m->auto_smooth != s->auto_smooth || m->auto_smooth_angle != s->auto_smooth_angle || memcmp(&m->wn, &s->wn, sizeof m->wn) != 0)
        changed |= MESH_SNAP_SHADING;
    if (m->no_uv != s->no_uv || memcmp(m->uv_name, s->uv_name, sizeof m->uv_name) != 0) changed |= MESH_SNAP_UV;
    if (m->vgroup_active != s->vgroup_active || m->refcount != s->refcount) changed |= MESH_SNAP_OTHER;
    for (int k = 0; k < SNAP_SCULPT; k++)
        if (w.changed[SNAP_NFIELDS + s->vgroup_count + k]) changed |= MESH_SNAP_OTHER;
    if ((m->sd ? m->sd->mr : NULL) != s->mr) changed |= MESH_SNAP_OTHER;
    if ((m->sd ? m->sd->layers : NULL) != s->layers) changed |= MESH_SNAP_OTHER; // I30
    changed |= snap_restore_attrs(m, s);
    changed |= snap_restore_skin(m, s);
    changed |= snap_restore_keys(m, s);
    snap_restore_sd(m, s, NULL);
    m->auto_smooth = s->auto_smooth;
    m->auto_smooth_angle = s->auto_smooth_angle;
    m->wn = s->wn;
    m->no_uv = s->no_uv;
    memcpy(m->uv_name, s->uv_name, sizeof m->uv_name);
    m->vgroup_active = s->vgroup_active;
    m->refcount = s->refcount;

    if (changed & MESH_SNAP_TOPOLOGY) {
        // The faces changed with the same counts: edges, render vertices and fans again; the edge flags after
        uint8_t* eflag = malloc(m->edge_count ? m->edge_count : 1);
        if (eflag && m->eflag) memcpy(eflag, m->eflag, m->edge_count);
        uint32_t edges = m->edge_count;
        float* values[2] = { m->ecrease, m->ebweight }; // already the snapshot's, in its edge order
        m->ecrease = m->ebweight = NULL;
        mesh_rebuild(m);
        if (m->edge_count == edges) {
            m->ecrease = values[0];
            m->ebweight = values[1];
        } else {
            free(values[0]);
            free(values[1]);
        }
        if (eflag && m->eflag && m->edge_count == edges) {
            bool sharp = false;
            for (uint32_t e = 0; e < m->edge_count && !sharp; e++) sharp = ((m->eflag[e] ^ eflag[e]) & MESH_EDGE_SHARP) != 0;
            memcpy(m->eflag, eflag, m->edge_count);
            if (sharp) mesh_shading_changed(m);
        }
        free(eflag);
    } else if (changed & MESH_SNAP_SHADING) {
        m->shade_revision++;
        mesh_shading_changed(m);
    } else if (changed & MESH_SNAP_POSITIONS) {
        // The vertices of the blocks that changed (a superset of the moved ones)
        uint32_t per = (uint32_t)(SNAP_CHUNK / sizeof(vec3)), n = 0, nc = s->arrays[SNAP_CO].nchunks;
        for (uint32_t k = 0; k < nc; k++) n += w.co_chunks[k] ? per : 0;
        uint32_t* verts = (uint64_t)n * 2 <= m->vert_count ? malloc(sizeof *verts * (n ? n : 1)) : NULL;
        if (verts) {
            n = 0;
            for (uint32_t k = 0; k < nc; k++)
                for (uint32_t v = k * per; w.co_chunks[k] && v < (k + 1) * per && v < m->vert_count; v++) verts[n++] = v;
            mesh_update_positions_verts(m, verts, n);
            free(verts);
        } else {
            mesh_update_positions(m);
        }
    }
    if (changed & MESH_SNAP_UV) m->uv_revision++;
    if (changed & MESH_SNAP_WEIGHTS) m->weight_revision++;
    if (w.changed[8]) m->pick_revision++; // face_pick
    if (changed & (MESH_SNAP_SELECTION | MESH_SNAP_OTHER | MESH_SNAP_UV)) m->overlay_dirty = true;
    if (w.changed[SNAP_EFLAG] || w.changed[SNAP_CREASE] || w.changed[SNAP_CREASE + 1] || values_dropped) m->overlay_dirty = true; // seams, creases
    if (co_chunks) { // the caller wants to know which position blocks changed (a sculpt session's leaves)
        *co_chunks = w.co_chunks;
        w.co_chunks = NULL;
        if (chunk_verts) *chunk_verts = (uint32_t)(SNAP_CHUNK / sizeof(vec3));
    }
    free(w.jobs);
    free((void*)w.changed);
    free(w.co_chunks);
    return changed;
}

int mesh_snap_restore(Mesh* m, const MeshSnap* s) { return mesh_snap_restore_ex(m, s, NULL, NULL); }

// Everything of a key list that an undo step may change: the list, each key's settings and value, and its offsets
// (by their revision: the offsets themselves are shared between the copies).
static uint64_t snap_keys_hash(const ShapeKeys* sk) {
    uint64_t h = 1469598103934665603ull;
    if (!sk) return 0;
    const uint8_t* p;
#define MIX(ptr, n)                                              \
    for (p = (const uint8_t*)(ptr); p < (const uint8_t*)(ptr) + (n); p++) h = (h ^ *p) * 1099511628211ull
    MIX(&sk->count, sizeof sk->count);
    MIX(&sk->active, sizeof sk->active);
    MIX(&sk->use_relative, sizeof sk->use_relative);
    MIX(&sk->eval_time, sizeof sk->eval_time);
    MIX(&sk->show_only, sizeof sk->show_only);
    MIX(&sk->edit_mode, sizeof sk->edit_mode);
    MIX(&sk->edit_key, sizeof sk->edit_key);
    MIX(sk->name, strlen(sk->name));
    for (int i = 0; i < sk->count; i++) {
        const ShapeKey* k = &sk->keys[i];
        MIX(k->name, strlen(k->name));
        MIX(k->vgroup, strlen(k->vgroup));
        MIX(&k->value, sizeof k->value);
        MIX(&k->slider_min, sizeof k->slider_min);
        MIX(&k->slider_max, sizeof k->slider_max);
        MIX(&k->relative, sizeof k->relative);
        MIX(&k->mute, sizeof k->mute);
        MIX(&k->lock_shape, sizeof k->lock_shape);
        MIX(&k->interp, sizeof k->interp);
        MIX(&k->pos, sizeof k->pos);
        MIX(&k->n, sizeof k->n);
        MIX(&k->vi, sizeof k->vi); // shared arrays: the same pointer is the same data
        MIX(&k->d, sizeof k->d);
    }
#undef MIX
    return h ? h : 1;
}

// The shape keys as the snapshot has them. (They were not part of the snapshot before I22: undoing a key's value, a
// new key or a removed one left the keys as they were.)
static int snap_restore_keys(Mesh* m, const MeshSnap* s) {
    if (!s->keys && !m->sk) return 0;
    if (s->keys && m->sk && snap_keys_hash(m->sk) == s->keys_hash) return 0;
    uint32_t rev = m->sk ? m->sk->revision : 0; // the revision only goes up: what is keyed by it never sees it again
    shapekeys_free(m->sk);
    m->sk = NULL;
    if (s->keys && !shapekeys_copy(&m->sk, s->keys)) m->sk = NULL;
    if (m->sk) m->sk->revision = (m->sk->revision > rev ? m->sk->revision : rev) + 1;
    return MESH_SNAP_OTHER;
}

static int snap_restore_skin(Mesh* m, const MeshSnap* s) {
    const SkinLayers* want = s->skin ? s->skin->sl : NULL;
    if (!want && !m->skl) return 0;
    if (want && m->skl && want->revision == m->skl->revision) return 0;
    skin_free(m->skl);
    m->skl = skin_copy(want);
    return MESH_SNAP_OTHER;
}

static int snap_restore_attrs(Mesh* m, const MeshSnap* s) {
    const MeshAttrs* want = s->attrs ? s->attrs->a : NULL;
    if (mesh_attrs_equal(m->attrs, want)) return 0;
    mesh_attrs_free(m->attrs);
    m->attrs = mesh_attrs_copy(want);
    return MESH_SNAP_OTHER;
}
