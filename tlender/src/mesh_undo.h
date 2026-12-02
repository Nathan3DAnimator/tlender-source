// Undo snapshots of meshes that share memory between steps. The editable arrays (positions, selection, faces, UVs,
// flags, vertex groups...) are cut in blocks; a block equal to the one at the same place in the previous snapshot of
// the same mesh is shared (reference counted), so a step that moves a tenth of the vertices stores about a tenth of
// the positions and nothing else. The derived data (edges, render vertices, fans) is not stored: restoring rebuilds
// only what the arrays that changed need, in place (the GPU buffers stay).
//
// A new editable array on Mesh (a session adding per-vertex, per-loop, per-face or per-edge data) needs its row in
// SNAP_FIELDS (mesh_undo.c), or undo will not bring it back.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "mesh.h"

typedef struct MeshSnap MeshSnap;

// What a restore changed (bits).
enum {
    MESH_SNAP_POSITIONS = 1,
    MESH_SNAP_TOPOLOGY = 2,
    MESH_SNAP_SHADING = 4,
    MESH_SNAP_SELECTION = 8,
    MESH_SNAP_UV = 16,
    MESH_SNAP_WEIGHTS = 32,
    MESH_SNAP_OTHER = 64,
};

// prev: the last snapshot of the same mesh (NULL: none), whose equal blocks are shared. NULL without memory.
MeshSnap* mesh_snap_capture(const Mesh* m, const MeshSnap* prev);
// Into m (a used mesh, keeping its GPU buffers and caches, or a reset one): only the blocks that differ are copied,
// then the mesh is rebuilt (topology), its shading redone, or its positions updated (partially when few moved).
// Returns the MESH_SNAP_* bits of what changed (0: m was already equal); -1 without memory (m unchanged).
int mesh_snap_restore(Mesh* m, const MeshSnap* s);
// The same; co_chunks (malloc'd, NULL after a whole restore) gets a byte per block of chunk_verts positions: 1 where they
// changed (a sculpt session refreshes those vertices' leaves only).
int mesh_snap_restore_ex(Mesh* m, const MeshSnap* s, uint8_t** co_chunks, uint32_t* chunk_verts);
void mesh_snap_free(MeshSnap* s);
// Memory: of every block alive (all snapshots), and of the blocks only this snapshot holds.
size_t mesh_snap_memory(void);
size_t mesh_snap_own_bytes(const MeshSnap* s);
