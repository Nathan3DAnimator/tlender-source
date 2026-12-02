// The data layout of the cloth solver's buffers (kernel/cloth_kernel.h has the method; cloth_solver.c and cloth_gpu.c
// fill them). Shared by C and GLSL.
#ifndef CLOTH_LAYOUT_H
#define CLOTH_LAYOUT_H

// Parameters at the start of the float data
#define CKP_H 0           // the substep (seconds)
#define CKP_TRI 1         // offsets of the record sections in the float data
#define CKP_HINGE 2
#define CKP_SPRING 3
#define CKP_CONTACT 4     // per vertex CKC_SLOTS collider contact records (found each substep by ck_detect_vertex)
#define CKP_STRAIN 5      // the strain limit: offset in the index data of per-vertex starts (n + 1) then the neighbor
                          //   vertices of its limited edges; 0: no limit
#define CKP_BOUND 6       // per vertex: the conservative displacement bound (self collision), 0 = none
#define CKP_FRICTION_EPS 7 // the static friction's displacement threshold (m per substep)
#define CKP_VT 8          // offsets in the index data: per-vertex starts (n + 1) then the items, for the
#define CKP_VH 9          //   triangles (tri * 4 + corner), hinges (hinge * 4 + local), springs (spring * 2 + side),
#define CKP_VS 10         //   collider contacts (record index) and self contacts (record * 4 + role)
#define CKP_VC 11
#define CKP_STRAINLEN 12  // the strain limit: offset in the float data of each limited edge's longest length (by item)
#define CKP_N 13          // vertices
#define CKP_COLL 14       // the collider triangles: per triangle its corners at the frame's start and end (18 floats)
#define CKP_T0 15         // the substep's start and end as fractions of the frame (the colliders and pins are
#define CKP_T1 16         //   interpolated between the frame's start and end)
#define CKP_TETHER 17     // per vertex: the long range attachment (anchor vertex bits, -1 none; length); 0: no section
#define CKP_TETHER_K 18   // its stiffness per kg (/ h^2 applied by the caller)
#define CKP_STEP 19       // per vertex: the trust region of one Newton step (m; 0.4 of its shortest rest edge)
#define CKP_FLAGS 20      // CKF_* bits
#define CKP_CGRID 21      // the colliders' hash grid header (CKG_*), 0: no colliders
#define CKP_CDIST 22      // the cloth's collision distance (m)
#define CKP_KAPPA 23      // the contact stiffness: kappa * m / h^2
#define CKP_VFLAG 24      // per vertex: CVF_* bits (as int bits)
#define CKP_CREACH 25     // the largest reach of a vertex's collider search (the grid's inflation)
#define CKP_CDAMP 26      // the collision damping (0..1: share of the approaching normal speed taken away)
#define CKP_VKC 27        // per vertex: the base of its contact stiffness (10 times its elastic stiffness: contacts must win)
#define CKP_SSLOT 28      // per vertex CKV_SLOTS self contacts (found each substep by ck_detect_self); 0: no self collision
#define CKP_SCELL 29      // the self collision grid's cell (m: the search radius); 0: no self collision
#define CKP_SMASK 30      // its buckets - 1 (bits)
#define CKP_SRAD 31       // the self contact radius (m)
#define CKP_SFRIC 32      // the self friction coefficient
#define CKP_REST 33       // per vertex: its rest position (vec4), the self collision's test of neighbors at rest
#define CKP_SMOVE 34      // the substeps the self contacts found at a substep's start serve (their reach covers that motion)
#define CKP_PRESS 35      // the pressure of the substep (Pa; found at its start from the volume), 0: none
#define CKP_P0 36         // the uniform pressure (Pa)
#define CKP_PGAIN 37      // Pa per unit of (rest volume / volume - 1), at most the stable gain of the substep; 0: no volume term
#define CKP_V0 38         // the rest (target) volume (m^3)
#define CKP_PON 39        // 1: pressure on
#define CKP_COUNT 40      // (a multiple of 4: the records after the parameters are read as vec4)
#define CKC_SLOTS 3       // collider contacts kept per vertex (the nearest triangles)
#define CKV_SLOTS 4       // self contacts kept per vertex (the nearest triangles)
#define CKV_SIZE 4        // self contact: triangle (bits, -1: free slot), stiffness, side (+1 / -1 along the triangle's
                          // normal), distance found
#define CKG_SIZE 8        // grid header: lo xyz, cell, mask (bits), starts (bits, into the index data), items (bits), 0
#define CVF_FIXED 1
#define CVF_NO_SELF 2
#define CVF_NO_OBJ 4
#define CKF_LINE_SEARCH 1 // the backtracking line search of large steps
#define CKF_NO_BEND 2     // (experiments) the hinges left out
#define CKF_NO_SELF 4     // (experiments) the self contacts found but left out of the solve


#define CKT_SIZE 16 // triangle: a b c (bits), rest area, D (2x2 inverse rest frame) d00 d01 d10 d11,
                    // Yu tension, Yu compression, Yv tension, Yv compression, G, kd, 0, 0
#define CKH_SIZE 8  // hinge: v0 v1 (the edge) v2 v3 (the opposite vertices) (bits), rest angle, k, kd, 0
#define CKS_SIZE 12 // spring: i j (bits), rest length, k, kd, force limit (0 none), m (bits; -1: two vertices), p0, a0, 0, 0, 0
                    // (with m: a rope's bending across the edges i-m and m-j; ck_line_bend)
#define CKC_SIZE 8  // collider contact: triangle (bits, into the CKP_COLL section; -1: free slot), side (+1 / -1
                    // along its normal), radius, friction, stiffness, distance found, 0, 0
#define CKL_SIZE 28 // collider triangle: a b c at the frame's start, a b c at its end (each xyz + 1 pad: vec4 reads),
                    // then outer thickness, inner thickness, friction, single sided (0 / 1)

#endif
