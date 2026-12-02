// The undo history's safety without memory and its memory limit (app.c's undo_capture / undo_push / undo_apply).
//
// A step is kept whole or not at all: a mesh whose snapshot failed left a NULL slot, and undoing to that step freed
// the mesh while objects still pointed at it (crash later, far from the cause). undo_meshes_capture takes every used
// mesh or none; app.c drops the whole state when any part of it could not be copied.
//
// The limit counts what the states hold: the mesh blocks (mesh_snap_memory, with the named attributes and shape keys
// of the snapshots) and each state's own bytes (undo_bytes_*: objects, armatures, curves, hair, node trees, keys...).
// Preferences > Undo > Memory: -1 automatic (undo_memory_default_mb of the RAM), 0 no limit, > 0 megabytes.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Mesh;
struct MeshSnap;
struct Armature;
struct Curve;
struct Hair;
struct NodeTree;

// The states always kept by the memory limit (the original and at least 3 steps), when the step count allows.
#define UNDO_MIN_STATES 4

// --- Allocation failure injection (tests only; off in the app unless a test turns it on) ---
// From now on the n-th guarded allocation (1 = the next one) fails, once; 0 turns it off.
void undo_guard_fail_after(int n);
// Every guarded allocation calls this: true when it must fail (the counter reached the chosen one). Thread-safe.
bool undo_guard_fail(void);
// Guarded allocations (malloc / calloc that also fail when undo_guard_fail says so).
void* undo_guard_malloc(size_t size);
void* undo_guard_calloc(size_t count, size_t size);

// --- Mesh snapshots of a state, all or nothing ---
// out: cap slots (zeroed by the caller). Every used mesh of meshes[0..cap) is captured, sharing blocks with prev
// (prev_cap slots, NULL: none). False when one could not be captured: every snapshot made here is freed and out is
// all NULL again (the state must then be dropped, never kept with a missing mesh).
bool undo_meshes_capture(struct MeshSnap** out, const struct Mesh* meshes, int cap, struct MeshSnap* const* prev, int prev_cap);

// --- Bytes a state holds (estimates of the allocations of each copy; shared blocks are not counted here) ---
size_t undo_bytes_armature(const struct Armature* a);
size_t undo_bytes_curve(const struct Curve* c);
size_t undo_bytes_hair(const struct Hair* h);
size_t undo_bytes_nodetree(const struct NodeTree* t); // the nodetree_pack of t (0 for NULL)

// --- The limit ---
// The machine's physical RAM in bytes (0 when unknown).
uint64_t undo_physical_ram(void);
// The automatic limit for that RAM: a quarter of it, from 256 MB up to 4096 MB (256 MB when the RAM is unknown).
int undo_memory_default_mb(uint64_t ram_bytes);
// The limit in bytes for the preference (-1 automatic, 0 none: returns 0, > 0 megabytes).
size_t undo_memory_limit_bytes(int pref_mb, uint64_t ram_bytes);
// The oldest state must go: a limit is set, the total is over it and more than the kept minimum remains.
bool undo_over_limit(size_t total_bytes, size_t limit_bytes, int states);
