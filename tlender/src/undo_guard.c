// The undo history's safety without memory and its memory limit (undo_guard.h).
#include "undo_guard.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "armature.h"
#include "curve.h"
#include "hair.h"
#include "mesh.h"
#include "mesh_undo.h"
#include "nodes.h"
#include "platform.h"

// --- Allocation failure injection ---

static volatile int32_t g_fail_left = 0; // guarded allocations until the one that fails (0: off)

void undo_guard_fail_after(int n) { tl_atomic_store(&g_fail_left, n > 0 ? n : 0); }

bool undo_guard_fail(void) {
    if (tl_atomic_load(&g_fail_left) <= 0) return false; // the app: never on
    for (;;) {
        int32_t v = tl_atomic_load(&g_fail_left);
        if (v <= 0) return false;
        if (tl_atomic_cas(&g_fail_left, v, v - 1)) return v == 1;
    }
}

void* undo_guard_malloc(size_t size) { return undo_guard_fail() ? NULL : malloc(size ? size : 1); }

void* undo_guard_calloc(size_t count, size_t size) {
    return undo_guard_fail() ? NULL : calloc(count ? count : 1, size ? size : 1);
}

// --- Mesh snapshots of a state, all or nothing ---

bool undo_meshes_capture(MeshSnap** out, const Mesh* meshes, int cap, MeshSnap* const* prev, int prev_cap) {
    for (int i = 0; i < cap; i++) {
        out[i] = NULL;
        if (!meshes[i].used) continue;
        const MeshSnap* before = prev && i < prev_cap ? prev[i] : NULL;
        out[i] = undo_guard_fail() ? NULL : mesh_snap_capture(&meshes[i], before);
        if (!out[i]) { // one missing mesh: none (the state is dropped whole)
            for (int k = 0; k < i; k++) {
                mesh_snap_free(out[k]);
                out[k] = NULL;
            }
            return false;
        }
    }
    return true;
}

// --- Bytes a state holds ---

size_t undo_bytes_armature(const Armature* a) {
    if (!a) return 0;
    return sizeof *a + sizeof *a->bones * (size_t)(a->bone_count > 0 ? a->bone_count : 0) +
           sizeof *a->picker * (size_t)(a->picker_count > 0 ? a->picker_count : 0);
}

size_t undo_bytes_curve(const Curve* c) {
    if (!c) return 0;
    size_t b = sizeof *c + sizeof *c->splines * (size_t)(c->spline_count > 0 ? c->spline_count : 0);
    for (int i = 0; c->splines && i < c->spline_count; i++)
        b += sizeof *c->splines[i].pts * (size_t)(c->splines[i].count > 0 ? c->splines[i].count : 0);
    return b;
}

size_t undo_bytes_hair(const Hair* h) {
    if (!h) return 0;
    const HairGuides* g = &h->guides;
    size_t per_curve = sizeof *g->start + sizeof *g->tri + sizeof *g->bary + sizeof *g->uv + sizeof *g->sel;
    return sizeof *h + per_curve * (size_t)g->count + sizeof *g->start + sizeof *g->pts * (size_t)g->pt_count;
}

size_t undo_bytes_nodetree(const NodeTree* t) {
    if (!t) return 0;
    // nodetree_pack: the header, the used nodes and links, the fields after the links
    size_t head = offsetof(NodeTree, nodes), tail = sizeof *t - offsetof(NodeTree, links) - sizeof t->links;
    return head + sizeof t->nodes[0] * (size_t)(t->node_count > 0 ? t->node_count : 0) +
           sizeof t->links[0] * (size_t)(t->link_count > 0 ? t->link_count : 0) + tail;
}

// --- The limit ---

uint64_t undo_physical_ram(void) {
    static uint64_t s_ram = 0;
    if (s_ram) return s_ram;
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) s_ram = (uint64_t)ms.ullTotalPhys;
#else
    long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page > 0) s_ram = (uint64_t)pages * (uint64_t)page;
#endif
    return s_ram;
}

int undo_memory_default_mb(uint64_t ram_bytes) {
    if (!ram_bytes) return 256;
    uint64_t mb = (ram_bytes >> 20) / 4;
    if (mb < 256) mb = 256;
    if (mb > 4096) mb = 4096;
    return (int)mb;
}

size_t undo_memory_limit_bytes(int pref_mb, uint64_t ram_bytes) {
    if (pref_mb == 0) return 0;
    uint64_t mb = pref_mb < 0 ? (uint64_t)undo_memory_default_mb(ram_bytes) : (uint64_t)pref_mb;
    uint64_t b = mb << 20;
    return b > (uint64_t)SIZE_MAX ? SIZE_MAX : (size_t)b;
}

bool undo_over_limit(size_t total_bytes, size_t limit_bytes, int states) {
    return limit_bytes && total_bytes > limit_bytes && states > UNDO_MIN_STATES;
}
