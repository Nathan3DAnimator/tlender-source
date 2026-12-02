// The cloth / soft body solver (kernel/cloth_kernel.h has the method): Vertex Block Descent over a mesh's vertices in
// world space, independent of the scene (cloth.c feeds it). A ClothSim is built once from the rest shape and the
// material (ClothMaterial: Blender's settings already converted), then stepped frame by frame with the pin targets and
// the colliders of the frame; the substeps interpolate both between the frame's start and end.
//
// The same step runs on the CPU (the colors of the vertex graph in parallel, tl_parallel_for) and on the GPU
// (cloth_gpu.c, the same kernel in a compute shader); the collision detection is shared (contacts found at each
// substep's start).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct ClothGpu;
struct PhysWorld;
struct PhysWeights;

// The material in SI units (cloth.c converts Blender's settings).
typedef struct ClothMaterial {
    float tension, compression;   // membrane modulus along the warp (u), N/m
    float weft_tension, weft_compression; // along the weft (v)
    float shear;                  // shear modulus, N/m
    float bend;                   // bending stiffness (N m / rad^2 per unit of the hinge's weight)
    float damp_stretch, damp_shear, damp_bend; // Rayleigh coefficients (seconds)
    float air;                    // air drag per vertex (N s / m)
    float pin_stiffness;          // N/m at pin weight 1 (soft pins)
    float sew_stiffness, sew_force_max; // the sewing springs (zero length)
    float pressure;               // uniform pressure (Pa); with volume: added to factor * (V0 / V - 1)
    float pressure_factor;
    float target_volume;          // m^3, 0: the rest volume
    bool use_pressure, use_pressure_volume;
    float collide_distance;       // the cloth's own collision distance (Blender's distance_min)
    float friction;               // the cloth's collision friction coefficient (Coulomb)
    float collide_damping;        // 0..1: the approaching normal speed taken away on contact (the separating one always)
    bool collide_objects;
    bool self_collide;
    float self_distance, self_friction;
    float wind_factor;            // how much the fields push on the faces (aerodynamic)
    // Soft body: shape matching clusters of radius cluster_radius (m, around sampled vertices) pulling with stiffness
    // shape_stiffness (times m / h^2: the share of the gap to the goal closed per iteration, as position based shape
    // matching); 0 = none (cloth).
    float cluster_radius, shape_stiffness;
    float goal_stiffness, goal_damp; // the soft body's goal springs (to the animated input), N/m at weight 1
    // Long range attachments (Kim et al. 2012): each free vertex stays within its rest geodesic distance to the nearest
    // pinned vertex times 1 + tether_slack (hanging cloth does not stretch more than its material says).
    bool tethers;
    float tether_slack;
} ClothMaterial;

typedef struct ClothSimDesc {
    int vert_count;
    const vec3* rest;             // world space
    int tri_count;
    const uint32_t (*tris)[3];
    const uint32_t* tri_face;     // the face of each triangle (NULL: none): a quad's inner diagonal gets no hinge (Blender's
                                  // bending is across the faces' edges only)
    const float (*tri_uv)[3][2];  // UVs per corner (warp along u), NULL: isotropic frames
    const float* mass;            // kg per vertex
    const float* pin;             // 0..1 per vertex (NULL: none); >= 0.999 is fixed
    const float* stiff_scale;     // per vertex, scales the membrane (NULL: 1)
    const float* bend_scale;      // per vertex (NULL: 1)
    const float* shrink;          // per vertex 0..1 of shrink (negative grows), NULL: none
    const uint8_t* no_self;       // per vertex: out of the self collision (NULL: all in)
    const uint8_t* no_objects;    // per vertex: out of the object collision (NULL: all in)
    int sew_count;
    const uint32_t (*sew)[2];     // vertex pairs pulled together
    int spring_count;             // springs at their rest length (ropes: stretch and bending), after the sewing ones
    const uint32_t (*springs)[2];
    const float* spring_k;        // N/m each
    const uint8_t* spring_limit;  // per spring: its stretch is limited like the triangles' edges (ropes: the stretch springs), NULL: none
    const int32_t* spring_mid;     // per spring: -1, or the middle vertex of a rope's bending across two edges (the spring's ends
                                  // are the outer ones; ck_line_bend; spring_k is then its k, N/m); NULL: all -1
    ClothMaterial mat;
} ClothSimDesc;

// The colliders of a frame: triangles in world space at the frame's start (p0) and end (p1).
typedef struct ClothColliders {
    int tri_count, tri_cap;
    vec3 (*p0)[3];
    vec3 (*p1)[3];
    float* outer;      // thickness added to the cloth's distance (Blender's thickness_outer)
    float* inner;      // how deep a vertex may be inside and still be pushed out (single sided)
    float* friction;   // the collider's cloth friction coefficient
    uint8_t* single;   // single sided: the normal decides the outside (Blender's use_normal)
    float outer_max;
} ClothColliders;

void cloth_colliders_clear(ClothColliders* c); // keeps the memory
void cloth_colliders_free(ClothColliders* c);
// Appends a collider's triangles (indices into its world positions at the start and end; p1 may equal p0).
bool cloth_colliders_add(ClothColliders* c, const vec3* p0, const vec3* p1, const uint32_t (*tris)[3], int tri_count,
                         float outer, float inner, float friction, bool single);
void cloth_colliders_build(ClothColliders* c); // after the last add (nothing to do now: kept for callers)

typedef struct ClothSim ClothSim;

ClothSim* cloth_sim_create(const ClothSimDesc* d);
void cloth_sim_free(ClothSim* s);
int cloth_sim_vert_count(const ClothSim* s);
// The current positions and velocities (world space).
const vec3* cloth_sim_positions(const ClothSim* s);
const vec3* cloth_sim_velocities(const ClothSim* s);
// The sewing springs, in the order of ClothSimDesc.sew (the invalid pairs left out): turned off and on without
// building the solver again (S20: the welds a tear breaks). A spring that is off pulls nothing.
int cloth_sim_sew_count(const ClothSim* s);
void cloth_sim_sew_enable(ClothSim* s, int i, bool on);
bool cloth_sim_sew_enabled(const ClothSim* s, int i);
// Starts over at these positions with zero velocity.
void cloth_sim_reset(ClothSim* s, const vec3* pos);
// Restores a saved state (positions and velocities, n each).
void cloth_sim_set_state(ClothSim* s, const vec3* pos, const vec3* vel);
// The rest of what the solver carries from one frame to the next (the bake on disk, simcache.h): the accelerations of
// the last substep, which are the next solve's first guess, and the clusters' rotations. With them a simulation that
// stopped at a frame goes on exactly as if it had not. Floats; set after cloth_sim_set_state.
int cloth_sim_extra_count(const ClothSim* s);
void cloth_sim_extra_get(const ClothSim* s, float* out);
void cloth_sim_extra_set(ClothSim* s, const float* in);

typedef struct ClothStepInput {
    float dt;                     // the frame's duration (seconds)
    int substeps;                 // Blender's quality
    int iterations;               // VBD iterations per substep
    vec3 gravity;                 // m/s^2 (the weights applied)
    const vec3* target0;          // pin / goal targets at the frame's start and end (world; NULL: the rest shape)
    const vec3* target1;
    const ClothColliders* colliders; // NULL: none
    const struct PhysWorld* world;   // force fields (NULL: none)
    const struct PhysWeights* weights;
    int step_index;               // a counter for the fields' randomness
    bool gpu;                     // run on the GPU when it is available
} ClothStepInput;

typedef struct ClothStepStats {
    int contacts, self_contacts;
    double ms_total, ms_detect, ms_solve;
    double ms_gpu;                // the GPU submission (wall clock, upload and read back included)
    bool gpu;                     // the solve ran on the GPU
    float volume;
} ClothStepStats;

// One frame: substeps x (detection, iterations). False without memory.
bool cloth_sim_step(ClothSim* s, const ClothStepInput* in, ClothStepStats* st);

// The substeps a frame of dt needs so that every vertex's stiffness times h^2 over its mass stays under 40 (Gauss-Seidel
// then converges in one or two iterations: few iterations of a stiffer ratio diverge), at least min_substeps.
int cloth_sim_auto_substeps(const ClothSim* s, float dt, int min_substeps);
// The vertex graph's colors (tests).
int cloth_sim_color_count(const ClothSim* s);
// The energy terms of the current positions (tests): elastic (membrane, bending, springs, targets).
double cloth_sim_elastic_energy(const ClothSim* s);
// Minimal distance between non-adjacent primitives (tests of the self collision): point-triangle and edge-edge over
// pairs closer than radius; returns radius when none.
float cloth_sim_min_self_distance(const ClothSim* s, float radius);
// The dihedral angle of a hinge (edge xa xb, opposite p and q) and its gradient on the 4 vertices (tests); 1e30 when
// degenerate.
float cloth_hinge_angle_grad(vec3 xa, vec3 xb, vec3 p, vec3 q, vec3 grad[4]);
// Memory of the solver (bytes).
size_t cloth_sim_memory(const ClothSim* s);

// GPU (cloth_gpu.c): the step's iterations in a compute shader on the solver's own headless device. True when the
// device is there (made on first call).
bool cloth_gpu_available(void);
const char* cloth_gpu_name(void); // the GPU it runs on ("" without one)
