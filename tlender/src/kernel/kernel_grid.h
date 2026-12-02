// Sparse voxel grids of volume objects (OpenVDB files, smoke simulations), sampled the same way on the CPU and the GPU:
// render.c (render_volume.c) packs each grid of each volume object into kfloats as a brick map:
//   - a grid record (KGRID_*): world -> index transform (voxel centers at integer indices, OpenVDB's convention), the
//     first brick and the size of the brick table, where the table and the data are, components, the name's hash;
//   - the brick table: one int per brick of 8^3 voxels over the grid's active bounds (-1: empty, the background);
//   - the data: per brick 512 values (x fastest) of 1 or 3 floats.
// The object record says which grid records are its own (KOBJ_GRIDS, KOBJ_NGRIDS). Attributes are looked up by the
// name's hash (FNV-1a, kgrid_name_hash on the C side): "density", "temperature", "flame", "fuel", "color", "velocity".
#ifndef KERNEL_GRID_H
#define KERNEL_GRID_H

#include "kernel_types.h"

#define KGRID_W2I 0      // 12: rows of the world -> index map
#define KGRID_ORIGIN 12  // 3 ints: the first brick (index / 8)
#define KGRID_DIM 15     // 3 ints: bricks in the table
#define KGRID_TABLE 18   // int: kfloats offset of the brick table
#define KGRID_DATA 19    // int: kfloats offset of the bricks' values
#define KGRID_COMPS 20   // int: 1 or 3
#define KGRID_NAME 21    // int: the attribute id (KGRID_ID_*, or a hash of the name)
#define KGRID_BACKGROUND 22
#define KGRID_LEVELS 23 // int: 0 the table holds the bricks; 1 it holds blocks of 8^3 bricks, each the offset (from the
                         // table) of a table of 512 bricks: scattered grids, whose box of bricks would be huge
#define KGRID_SIZE 24

// Attribute ids (KGRID_NAME): the standard names have fixed ids, any other name its FNV-1a hash with the top bit set
// (render_volume.c's kgrid_name_id, also used by the node compiler).
#define KGRID_ID_DENSITY 1
#define KGRID_ID_TEMPERATURE 2
#define KGRID_ID_FLAME 3
#define KGRID_ID_COLOR 4
#define KGRID_ID_FUEL 5
#define KGRID_ID_VELOCITY 6

#ifdef KERNEL_GLOBALS_H // the samplers (the C side includes this file for the layout only)

// The grid record of an object's attribute, -1 when it has none (meshes: always).
KFN int kgrid_find(KG_ARG, int object, int id) {
    if (object < 0 || kd_int(kg, KD_NUM_GRIDS) == 0) return -1;
    int ob = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE;
    int first = kfetch_int(kg, ob + KOBJ_GRIDS), n = kfetch_int(kg, ob + KOBJ_NGRIDS);
    int base = kd_int(kg, KD_GRID_OFFSET);
    for (int i = 0; i < 64; i++) {
        if (i >= n) break;
        int g = base + (first + i) * KGRID_SIZE;
        if (kfetch_int(kg, g + KGRID_NAME) == id) return g;
    }
    return -1;
}

// One voxel (component c) by integer index; outside the active bricks: the background.
KFN float kgrid_voxel(KG_ARG, int g, int i, int j, int k, int c) {
    int two = kfetch_int(kg, g + KGRID_LEVELS), sh = two != 0 ? 6 : 3;
    int bx = (i >> sh) - kfetch_int(kg, g + KGRID_ORIGIN), by = (j >> sh) - kfetch_int(kg, g + KGRID_ORIGIN + 1);
    int bz = (k >> sh) - kfetch_int(kg, g + KGRID_ORIGIN + 2);
    int dx = kfetch_int(kg, g + KGRID_DIM), dy = kfetch_int(kg, g + KGRID_DIM + 1), dz = kfetch_int(kg, g + KGRID_DIM + 2);
    if (bx < 0 || by < 0 || bz < 0 || bx >= dx || by >= dy || bz >= dz) return kfetch(kg, g + KGRID_BACKGROUND);
    int table = kfetch_int(kg, g + KGRID_TABLE);
    int slot = kfetch_int(kg, table + bx + dx * (by + dy * bz));
    if (two != 0 && slot >= 0) slot = kfetch_int(kg, table + slot + ((i >> 3) & 7) + 8 * (((j >> 3) & 7) + 8 * ((k >> 3) & 7)));
    if (slot < 0) return kfetch(kg, g + KGRID_BACKGROUND);
    int comps = kfetch_int(kg, g + KGRID_COMPS);
    int v = (i & 7) + 8 * ((j & 7) + 8 * (k & 7));
    return kfetch(kg, kfetch_int(kg, g + KGRID_DATA) + (slot * 512 + v) * comps + c);
}

// Trilinear sample of a grid at a world position: (value, value, value) for scalar grids, the vector for vec3 ones.
KFN vec3 kgrid_sample(KG_ARG, int g, vec3 P) {
    vec3 p = v3(kfetch(kg, g + KGRID_W2I) * P.x + kfetch(kg, g + KGRID_W2I + 1) * P.y + kfetch(kg, g + KGRID_W2I + 2) * P.z +
                    kfetch(kg, g + KGRID_W2I + 3),
                kfetch(kg, g + KGRID_W2I + 4) * P.x + kfetch(kg, g + KGRID_W2I + 5) * P.y + kfetch(kg, g + KGRID_W2I + 6) * P.z +
                    kfetch(kg, g + KGRID_W2I + 7),
                kfetch(kg, g + KGRID_W2I + 8) * P.x + kfetch(kg, g + KGRID_W2I + 9) * P.y + kfetch(kg, g + KGRID_W2I + 10) * P.z +
                    kfetch(kg, g + KGRID_W2I + 11));
    float fx = floorf(p.x), fy = floorf(p.y), fz = floorf(p.z);
    int i = KINT(fx), j = KINT(fy), k = KINT(fz);
    float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
    int comps = kfetch_int(kg, g + KGRID_COMPS);
    vec3 r = v3_zero();
    for (int n = 0; n < 8; n++) {
        int ox = n & 1, oy = (n >> 1) & 1, oz = (n >> 2) & 1;
        float w = (ox != 0 ? tx : 1.0f - tx) * (oy != 0 ? ty : 1.0f - ty) * (oz != 0 ? tz : 1.0f - tz);
        if (w == 0.0f) continue;
        if (comps == 3) {
            r = v3_add(r, v3_scale(v3(kgrid_voxel(kg, g, i + ox, j + oy, k + oz, 0), kgrid_voxel(kg, g, i + ox, j + oy, k + oz, 1),
                                      kgrid_voxel(kg, g, i + ox, j + oy, k + oz, 2)),
                                   w));
        } else {
            float v = kgrid_voxel(kg, g, i + ox, j + oy, k + oz, 0);
            r = v3_add(r, v3_splat(v * w));
        }
    }
    return r;
}

// A scalar attribute of the object at P (vec3 grids: the mean), or `missing` when the object has none.
KFN float kgrid_attr_float(KG_ARG, int object, int id, vec3 P, float missing) {
    int g = kgrid_find(kg, object, id);
    if (g < 0) return missing;
    vec3 v = kgrid_sample(kg, g, P);
    return kfetch_int(kg, g + KGRID_COMPS) == 3 ? (v.x + v.y + v.z) * (1.0f / 3.0f) : v.x;
}

#endif // KERNEL_GLOBALS_H

#endif
