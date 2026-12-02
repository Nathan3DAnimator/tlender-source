#include "duplicate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature_mirror.h"
#include "platform.h"
#include "shapekey.h"

// Grows an array to hold need elements (realloc), aborting without memory like the mesh's own growth.
static void* reserve(void* p, uint32_t need, size_t elem) {
    if (need == 0) return p;
    void* q = realloc(p, (size_t)need * elem);
    if (!q) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    return q;
}

// --- Vertex pair set (open addressing): the edges of the selected faces near the selection's border ---------------

typedef struct PairSet {
    uint64_t* keys;
    uint32_t cap; // power of two
} PairSet;

static uint64_t pair_key(uint32_t a, uint32_t b) {
    uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
    return ((uint64_t)lo << 32) | hi;
}

static bool pairs_init(PairSet* p, uint32_t expected) {
    uint32_t cap = 16;
    while (cap < expected * 2) cap *= 2;
    p->cap = cap;
    p->keys = malloc(sizeof *p->keys * cap);
    if (!p->keys) return false;
    memset(p->keys, 0xff, sizeof *p->keys * cap);
    return true;
}

static uint32_t pairs_slot(const PairSet* p, uint64_t key) {
    uint32_t i = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 32) & (p->cap - 1);
    while (p->keys[i] != UINT64_MAX && p->keys[i] != key) i = (i + 1) & (p->cap - 1);
    return i;
}

static void pairs_add(PairSet* p, uint32_t a, uint32_t b) {
    uint64_t k = pair_key(a, b);
    p->keys[pairs_slot(p, k)] = k;
}

static bool pairs_has(const PairSet* p, uint32_t a, uint32_t b) {
    uint64_t k = pair_key(a, b);
    return p->keys[pairs_slot(p, k)] == k;
}

// --- Mesh ------------------------------------------------------------------------------------------------------------

// Blocks of the passes over the vertices and faces, on the thread pool (each block counts, a prefix sum gives its
// place in the copies, then each block writes its part: the same result as one thread).
#define DUP_BLOCKS 64

typedef struct DupJob {
    Mesh* m;
    uint32_t nv, nf, nl;
    uint32_t* map;     // per vertex: its copy, UINT32_MAX when not selected
    uint8_t* fsel;     // per face: all its vertices selected
    uint8_t* border;   // per vertex: on a face that isn't selected
    uint32_t vcount[DUP_BLOCKS], vbase[DUP_BLOCKS];               // selected vertices of each block
    uint32_t fcount[DUP_BLOCKS], lcount[DUP_BLOCKS], fbase[DUP_BLOCKS], lbase[DUP_BLOCKS]; // selected faces, loops
} DupJob;

static void block_range(uint32_t n, int b, uint32_t* lo, uint32_t* hi) {
    *lo = (uint32_t)((uint64_t)n * (uint64_t)b / DUP_BLOCKS);
    *hi = (uint32_t)((uint64_t)n * (uint64_t)(b + 1) / DUP_BLOCKS);
}

static void dup_count_verts(void* arg, int b) {
    DupJob* j = arg;
    uint32_t lo, hi, n = 0;
    block_range(j->nv, b, &lo, &hi);
    for (uint32_t v = lo; v < hi; v++) n += j->m->vsel[v] != 0;
    j->vcount[b] = n;
}

static void dup_map_verts(void* arg, int b) {
    DupJob* j = arg;
    uint32_t lo, hi, next = j->nv + j->vbase[b];
    block_range(j->nv, b, &lo, &hi);
    for (uint32_t v = lo; v < hi; v++) j->map[v] = j->m->vsel[v] ? next++ : UINT32_MAX;
}

static void dup_scan_faces(void* arg, int b) {
    DupJob* j = arg;
    const Mesh* m = j->m;
    uint32_t lo, hi, df = 0, dl = 0;
    block_range(j->nf, b, &lo, &hi);
    for (uint32_t f = lo; f < hi; f++) {
        const uint32_t* lp = m->loops + m->face_start[f];
        uint32_t n = m->face_size[f];
        bool all = true;
        for (uint32_t k = 0; k < n && all; k++) all = m->vsel[lp[k]];
        j->fsel[f] = all;
        if (all) {
            df++;
            dl += n;
        } else {
            for (uint32_t k = 0; k < n; k++) j->border[lp[k]] = 1; // the same value from any thread
        }
    }
    j->fcount[b] = df;
    j->lcount[b] = dl;
}

static void dup_copy_verts(void* arg, int b) {
    DupJob* j = arg;
    Mesh* m = j->m;
    uint32_t lo, hi;
    block_range(j->nv, b, &lo, &hi);
    for (uint32_t v = lo; v < hi; v++) {
        uint32_t c = j->map[v];
        if (c == UINT32_MAX) continue;
        m->co[c] = m->co[v];
        m->vsel[c] = true;
        m->vsel[v] = false;
        for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[c] = m->vgroups[g].w[v];
    }
}

static void dup_copy_faces(void* arg, int b) {
    DupJob* j = arg;
    Mesh* m = j->m;
    uint32_t lo, hi, fo = j->nf + j->fbase[b], l = j->nl + j->lbase[b];
    block_range(j->nf, b, &lo, &hi);
    for (uint32_t f = lo; f < hi; f++) {
        if (!j->fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 0; k < n; k++) m->loops[l + k] = j->map[m->loops[s + k]];
        if (m->uv) memcpy(m->uv + l, m->uv + s, sizeof *m->uv * n);
        if (m->lflag) memcpy(m->lflag + l, m->lflag + s, n);
        m->face_start[fo] = l;
        m->face_size[fo] = n;
        if (m->face_mat) m->face_mat[fo] = m->face_mat[f];
        if (m->fflag) m->fflag[fo] = m->fflag[f];
        if (m->face_pick) m->face_pick[fo] = m->face_pick[f];
        l += n;
        fo++;
    }
}

// Adds (a, b) to a growing pair list.
static void push_pair(uint32_t (**list)[2], uint32_t* count, uint32_t* cap, uint32_t a, uint32_t b) {
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 64;
        *list = reserve(*list, *cap, sizeof **list);
    }
    (*list)[*count][0] = a;
    (*list)[*count][1] = b;
    (*count)++;
}

uint32_t mesh_duplicate_selected(Mesh* m) {
    uint32_t nv = m->vert_count, nf = m->face_count, nl = m->loop_count;
    if (!nv || !m->vsel) return 0;
    DupJob* j = calloc(1, sizeof *j);
    if (!j) return 0;
    j->m = m;
    j->nv = nv;
    j->nf = nf;
    j->nl = nl;
    j->map = malloc(sizeof *j->map * nv);
    j->fsel = malloc(nf ? nf : 1);
    j->border = calloc(nv, 1);
    if (!j->map || !j->fsel || !j->border) {
        free(j->map);
        free(j->fsel);
        free(j->border);
        free(j);
        return 0;
    }
    tl_parallel_for(DUP_BLOCKS, dup_count_verts, j);
    uint32_t dv = 0;
    for (int b = 0; b < DUP_BLOCKS; b++) {
        j->vbase[b] = dv;
        dv += j->vcount[b];
    }
    uint32_t df = 0, dl = 0, dloose = 0;
    uint32_t (*wire)[2] = NULL, (*seam)[2] = NULL, (*sharp)[2] = NULL;
    uint32_t wire_count = 0, wire_cap = 0, seam_count = 0, seam_cap = 0, sharp_count = 0, sharp_cap = 0;
    if (!dv) goto done;
    tl_parallel_for(DUP_BLOCKS, dup_map_verts, j);
    // Faces whose vertices are all selected (Blender's selected faces); the vertices of the others are marked
    tl_parallel_for(DUP_BLOCKS, dup_scan_faces, j);
    for (int b = 0; b < DUP_BLOCKS; b++) {
        j->fbase[b] = df;
        j->lbase[b] = dl;
        df += j->fcount[b];
        dl += j->lcount[b];
    }
    // One pass over the edges: seams and sharp edges of the duplicated ones (set again by vertex pair after the
    // rebuild), and the candidates for loose copies. A selected edge on no selected face becomes a loose edge of the
    // copy; an edge with an end whose faces are all selected lies on one of them, so only edges with both ends on the
    // border need the set of the selected faces' edges there (a thin band, whatever the selection's size).
    const uint32_t* map = j->map;
    const uint8_t* border = j->border;
    uint32_t cand = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        if (map[a] == UINT32_MAX || map[b] == UINT32_MAX) continue;
        cand += border[a] && border[b];
        uint8_t fl = m->eflag ? m->eflag[e] : 0;
        if (fl & MESH_EDGE_SEAM) push_pair(&seam, &seam_count, &seam_cap, map[a], map[b]);
        if (fl & MESH_EDGE_SHARP) push_pair(&sharp, &sharp_count, &sharp_cap, map[a], map[b]);
    }
    if (cand) {
        uint32_t band = 0;
        for (uint32_t f = 0; f < nf; f++) {
            if (!j->fsel[f]) continue;
            const uint32_t* lp = m->loops + m->face_start[f];
            for (uint32_t k = 0, n = m->face_size[f]; k < n; k++) band += border[lp[k]] && border[lp[(k + 1) % n]];
        }
        PairSet ps = { 0 };
        if (pairs_init(&ps, band + 1)) {
            for (uint32_t f = 0; f < nf; f++) {
                if (!j->fsel[f]) continue;
                const uint32_t* lp = m->loops + m->face_start[f];
                for (uint32_t k = 0, n = m->face_size[f]; k < n; k++) {
                    uint32_t a = lp[k], b = lp[(k + 1) % n];
                    if (border[a] && border[b]) pairs_add(&ps, a, b);
                }
            }
            for (uint32_t e = 0; e < m->edge_count; e++) {
                uint32_t a = m->edges[e][0], b = m->edges[e][1];
                if (map[a] == UINT32_MAX || map[b] == UINT32_MAX || !border[a] || !border[b] || pairs_has(&ps, a, b)) continue;
                push_pair(&wire, &wire_count, &wire_cap, map[a], map[b]);
            }
            free(ps.keys);
        }
    }

    // Vertices (and their weights)
    uint32_t vcap = nv + dv;
    if (vcap > m->vert_cap) {
        m->co = reserve(m->co, vcap, sizeof *m->co);
        m->vsel = reserve(m->vsel, vcap, sizeof *m->vsel);
        for (int g = 0; g < m->vgroup_count; g++) {
            m->vgroups[g].w = reserve(m->vgroups[g].w, vcap, sizeof(float));
            memset(m->vgroups[g].w + m->vert_cap, 0, sizeof(float) * (vcap - m->vert_cap));
        }
        shapekeys_grow(m, m->vert_cap, vcap);
        m->vert_cap = vcap;
    }
    tl_parallel_for(DUP_BLOCKS, dup_copy_verts, j);
    m->vert_count = vcap;
    if (m->sk) // the copies take their sources' shape key offsets (ascending, so each is appended at the end)
        for (uint32_t v = 0; v < nv; v++)
            if (map[v] != UINT32_MAX) shapekeys_vert_copy(m, map[v], v);
    // Faces
    if (df) {
        uint32_t lcap = nl + dl, fcap = nf + df;
        if (lcap > m->loop_cap) {
            m->loops = reserve(m->loops, lcap, sizeof *m->loops);
            if (m->uv) m->uv = reserve(m->uv, lcap, sizeof *m->uv);
            if (m->lflag) m->lflag = reserve(m->lflag, lcap, sizeof *m->lflag);
            m->loop_cap = lcap;
        }
        if (fcap > m->face_cap) {
            m->face_start = reserve(m->face_start, fcap, sizeof *m->face_start);
            m->face_size = reserve(m->face_size, fcap, sizeof *m->face_size);
            if (m->face_mat) m->face_mat = reserve(m->face_mat, fcap, sizeof *m->face_mat);
            if (m->fflag) m->fflag = reserve(m->fflag, fcap, sizeof *m->fflag);
            if (m->face_pick) m->face_pick = reserve(m->face_pick, fcap, sizeof *m->face_pick);
            m->face_cap = fcap;
        }
        tl_parallel_for(DUP_BLOCKS, dup_copy_faces, j);
        m->loop_count = lcap;
        m->face_count = fcap;
    }
    // Loose edges: the wire edges found above, and the selected loose edges
    dloose = wire_count;
    for (uint32_t e = 0; e < m->loose_count; e++) dloose += map[m->loose[e][0]] != UINT32_MAX && map[m->loose[e][1]] != UINT32_MAX;
    if (dloose) {
        uint32_t base = m->loose_count;
        m->loose = reserve(m->loose, base + dloose, sizeof *m->loose);
        m->loose_cap = base + dloose;
        uint32_t w = base;
        for (uint32_t e = 0; e < base; e++) {
            uint32_t a = m->loose[e][0], b = m->loose[e][1];
            if (map[a] == UINT32_MAX || map[b] == UINT32_MAX) continue;
            m->loose[w][0] = map[a];
            m->loose[w++][1] = map[b];
        }
        if (wire_count) memcpy(m->loose + w, wire, sizeof *wire * wire_count);
        m->loose_count = w + wire_count;
    }
    mesh_rebuild(m);
    if (seam_count) mesh_set_seam_pairs(m, (const uint32_t(*)[2])seam, seam_count, true);
    if (sharp_count) {
        mesh_set_sharp_pairs(m, (const uint32_t(*)[2])sharp, sharp_count, true);
        mesh_shading_changed(m);
    }
    if (m->vgroup_count) mesh_weights_changed(m);
    if (m->uv) mesh_uv_changed(m);
    m->overlay_dirty = true;
done:
    free(wire);
    free(seam);
    free(sharp);
    free(j->map);
    free(j->fsel);
    free(j->border);
    free(j);
    return dv;
}

// --- Armature --------------------------------------------------------------------------------------------------------

int armature_duplicate_selected(Armature* a) {
    int n = a->bone_count, count = 0;
    for (int b = 0; b < n; b++) count += a->bones[b].select && !a->bones[b].hide;
    if (!count) return 0;
    if (n + count > a->bone_cap) {
        Bone* nb = realloc(a->bones, sizeof *nb * (size_t)(n + count));
        if (!nb) return 0;
        a->bones = nb;
        a->bone_cap = n + count;
    }
    int* copy_of = malloc(sizeof *copy_of * (size_t)n);
    if (!copy_of) return 0;
    for (int b = 0; b < n; b++) copy_of[b] = -1;
    int added = 0;
    for (int b = 0; b < n; b++) {
        if (!a->bones[b].select || a->bones[b].hide || copy_of[b] >= 0) continue;
        // A selected mirror pair gets one number on both sides ("X.L.001" / "X.R.001")
        char name[TL_BONE_NAME_LEN], mname[TL_BONE_NAME_LEN];
        bone_mirror_name(a->bones[b].name, mname, sizeof mname);
        int mb = strcmp(mname, a->bones[b].name) != 0 ? armature_find_bone(a, mname) : -1;
        bool pair = mb >= 0 && mb < n && a->bones[mb].select && !a->bones[mb].hide && copy_of[mb] < 0;
        if (pair) armature_pair_names(a, a->bones[b].name, name, mname);
        for (int side = 0; side < (pair ? 2 : 1); side++) {
            int src = side ? mb : b;
            Bone copy = a->bones[src];
            int nb = armature_add_bone(a, pair ? (side ? mname : name) : copy.name, copy.head, copy.tail);
            if (nb < 0) break;
            memcpy(copy.name, a->bones[nb].name, sizeof copy.name);
            a->bones[nb] = copy;
            copy_of[src] = nb;
            added++;
        }
    }
    for (int b = 0; b < n; b++) {
        int c = copy_of[b];
        if (c < 0) continue;
        Bone* nb = &a->bones[c];
        int p = a->bones[b].parent;
        if (p >= 0 && p < n && copy_of[p] >= 0) {
            nb->parent = copy_of[p];
        } else {
            nb->connected = false; // the parent stays the original's (Blender clears the connection)
        }
        // Constraints aimed at duplicated bones of this armature aim at their copies (Blender's updateDuplicateSubtarget)
        for (int k = 0; k < nb->con_count; k++) {
            BoneConstraint* con = &nb->cons[k];
            if (con->target_obj[0]) continue;
            for (int t = 0; t < n; t++) {
                if (copy_of[t] < 0) continue;
                const char* from = a->bones[t].name;
                const char* to = a->bones[copy_of[t]].name;
                if (strcmp(con->target, from) == 0) snprintf(con->target, sizeof con->target, "%s", to);
                if (strcmp(con->pole, from) == 0) snprintf(con->pole, sizeof con->pole, "%s", to);
                if (constraint_uses_list(con->type)) con_list_rename(con, from, to);
            }
        }
    }
    for (int b = 0; b < n; b++)
        if (copy_of[b] >= 0) a->bones[b].select = a->bones[b].select_head = a->bones[b].select_tail = false;
    if (a->active >= 0 && a->active < n && copy_of[a->active] >= 0) a->active = copy_of[a->active];
    free(copy_of);
    a->revision++;
    return added;
}

// --- Markers ---------------------------------------------------------------------------------------------------------

int scene_markers_duplicate_selected(Scene* s) {
    int n = s->marker_count, count = 0;
    for (int i = 0; i < n; i++) count += s->markers[i].select;
    if (!count) return 0;
    if (n + count > s->marker_cap) {
        TimeMarker* m = realloc(s->markers, sizeof *m * (size_t)(n + count));
        if (!m) return 0;
        s->markers = m;
        s->marker_cap = n + count;
    }
    for (int i = 0; i < n; i++) {
        if (!s->markers[i].select) continue;
        s->markers[s->marker_count++] = s->markers[i]; // the same name, as Blender
        s->markers[i].select = false;
    }
    return count;
}

// --- Constraints -----------------------------------------------------------------------------------------------------

// "IK" -> "IK.001": the lowest free number among the n constraints of list (Blender's unique constraint names).
static void unique_con_name(const BoneConstraint* list, int n, const char* name, char* out, size_t cap) {
    char stem[TL_BONE_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", name);
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9')
        stem[len - 4] = '\0';
    snprintf(out, cap, "%s", stem);
    for (int k = 1; k < 1000; k++) {
        bool taken = false;
        for (int i = 0; i < n && !taken; i++) taken = strcmp(list[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, cap, "%.24s.%03d", stem, k);
    }
}

int bone_constraint_duplicate(Bone* b, int index) {
    if (index < 0 || index >= b->con_count || b->con_count >= TL_BONE_MAX_CONSTRAINTS) return -1;
    BoneConstraint c = b->cons[index];
    unique_con_name(b->cons, b->con_count, c.name, c.name, sizeof c.name);
    b->cons[b->con_count] = c;
    int at = b->con_count++;
    while (at > index + 1) { // right after the original, as Blender's constraint.copy
        bone_constraint_move(b, at, -1);
        at--;
    }
    return at;
}

int bone_constraint_copy_to(Bone* dst, const BoneConstraint* c) {
    if (dst->con_count >= TL_BONE_MAX_CONSTRAINTS) return -1;
    BoneConstraint k = *c;
    unique_con_name(dst->cons, dst->con_count, c->name, k.name, sizeof k.name);
    dst->cons[dst->con_count] = k;
    return dst->con_count++;
}
