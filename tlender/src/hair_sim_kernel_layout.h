// The realistic hair solver's buffers (hair_sim_kernel.h): parameters and records, shared by C and GLSL.
#ifndef HAIR_SIM_KERNEL_LAYOUT_H
#define HAIR_SIM_KERNEL_LAYOUT_H

// --- Parameters (floats; ints stored as values) ---
#define HSP_POINTS 0       // points of every curve
#define HSP_CURVES 1
#define HSP_DT 2           // seconds per substep
#define HSP_SUBSTEPS 3
#define HSP_DAMP 4         // velocity kept per substep: 1 - damping
#define HSP_ITERS 5
#define HSP_STRETCH 6      // the most a segment stretches (fraction)
#define HSP_GRAVITY 7      // 3
#define HSP_FRICTION 10    // hair-hair friction 0..1
#define HSP_VOLUME 11      // volume preservation 0..1
#define HSP_SURF_FRICT 12  // friction on the surface and the colliders 0..1
#define HSP_MARGIN 13      // distance kept from the surface (m)
#define HSP_RADIUS 14      // the points' radius against the colliders (m)
#define HSP_FLAGS 15       // HSF_*
#define HSP_FOLLOW 16      // the part of the object's rigid motion the points follow this frame
#define HSP_MOTION 17      // 12: that motion (rows of a 3x4)
#define HSP_GRID_MIN 29    // 3: the hair-hair grid
#define HSP_GRID_CELL 32
#define HSP_GRID_RES 33    // 3
#define HSP_MOVING 36      // points that move
#define HSP_SDF_MIN 37     // 3: the surface field
#define HSP_SDF_CELL 40
#define HSP_SDF_RES 41     // 3
#define HSP_SDF_BAND 44    // cells of exact distances around the triangles
#define HSP_TRIS 45
#define HSP_SURF_M 46      // 12: the surface's object -> world (rows of a 3x4)
#define HSP_STEP 58        // frame number (the fields' noise)
#define HSP_AIR 59         // air drag 0..1 per second (the wind's grip): velocity toward the fields' wind
#define HSP_SIZE 64

#define HSF_FIELDS 1       // the physics world has force fields
#define HSF_COLLIDERS 2    // and colliders
#define HSF_SDF 4          // the own surface's field is on
#define HSF_GRID 8         // hair-hair friction / volume
#define HSF_FOLLOW 16      // the rigid motion at the first substep
#define HSF_GPU_COLLIDERS 32 // S2: colliders as signed distance grids made on the GPU (sdf_gpu.h; the GPU solver only)

// --- Per point rest data ---
#define HSR_DIR 0          // 3: the rest direction of the segment that ends here, in the root frame (unit)
#define HSR_LEN 3          // its rest length (world)
#define HSR_GLOBAL 4       // global shape stiffness of the point (per substep)
#define HSR_LOCAL 5        // local shape stiffness (per iteration)
#define HSR_RHO0 6         // the hair-hair grid's density at the point at rest (points per cell): volume pushes above it
#define HSR_SIZE 8

#define HST_SIZE 8         // last frame's target xyz, 0, this frame's target xyz, 0

#define HS_FIX_W 65536.0f    // density weights
#define HS_FIX_V 1048576.0f  // velocities (m per substep)
#define HS_GRID_HEAD 4       // ints after the cells: occupied cells, 3 spare
#define HS_FAR 1e30f
#define HS_NONE 2147483647u  // no triangle (the field's build)

#endif
