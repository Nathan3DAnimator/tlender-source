// NanoVDB files (.nvdb, plan item S40): the flat, pointer-less form of a VDB tree that GPU renderers read as one buffer
// (Cycles keeps its volumes in it). Written and read without the NanoVDB library, from the layout of its
// header (NanoVDB 32.11: GridData 672 B, TreeData 64 B, the root's table of 32 B tiles with one 64-bit key, upper nodes
// of 32^3 and lower of 16^3 children, leaves of 8^3 values, every node 32-byte aligned, breadth first; the file: a
// 16-byte header, a 176-byte metadata record and the name per grid, then the uncompressed buffer).
//
// One file segment per grid (as NanoVDB's writeGrids does for separate grids). Float and Vec3f grids; the tree stores
// only the active leaves of the VolumeGrid (no tiles), with the min / max / average / standard deviation of each node.
// The reader takes the files this writes and any uncompressed float / Vec3f NanoVDB file (constant tiles skipped).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "volume_grid.h"

bool nanovdb_write(const char* path, const VolumeGridSet* set, char* err, int cap);
bool nanovdb_read(const char* path, VolumeGridSet* out, char* err, int cap);
// One grid as a NanoVDB grid buffer (malloc'd, 32-byte aligned size in *size); NULL without memory or for an empty grid.
uint8_t* nanovdb_grid_buffer(const VolumeGrid* g, size_t* size);
