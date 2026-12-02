// Liquids: the solver's state and passes, shared by liquid.c (the simulation type, cache, bake), liquid_solver.c (the
// CPU passes), liquid_gpu.c (the same passes on the GPU) and liquid_surface.c (the surface). Not a public header.
//
// The method (see CLAUDE.md "Líquidos"): FLIP/APIC on a MAC grid (Zhu & Bridson 2005, Jiang et al. 2015 "The affine
// particle-in-cell method"), particles sorted by cell every substep (block-major cells, then the particle id, so every
// sum runs in the same order: deterministic), P2G per block of 8^3 cells into a tile, the cell types, gravity, the
// implicit viscosity, the boundary conditions, the pressure projection by CG preconditioned with a geometric multigrid
// V-cycle (McAdams et al. 2010) with the ghost fluid free surface (Enright et al. 2003: the face fraction theta and the
// surface tension's pressure jump), the divergence control (the particles' density pushes crowded cells apart), the
// velocity extrapolation, G2P (APIC + FLIP blend) and RK2 advection with the solids' push-out.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "liquid.h"
#include "math3d.h"

#define LQ_BLOCK 8
#define LQ_BLOCK_CELLS 512
#define LQ_TILE 10                 // P2G tile of a block: nodes B-1 .. B+8 per axis
#define LQ_MG_LEVELS 8
#define LQ_MG_SMOOTH 2             // red-black sweeps before and after the coarser level (V(2,2))
#define LQ_DENSITY_RATE 30.0f      // 1/s: the divergence control fixes a density error in about 1 / (rate * strength)
#define LQ_CP_EVERY 6              // an exact state every 6 frames (thinned by the cache budget): a jump back simulates <= 5

typedef enum LqCell { LQC_AIR = 0, LQC_FLUID = 1, LQC_SOLID = 2 } LqCell;

// The grid: `nx, ny, nz` cells (multiples of 8; the cells past the domain's `rx, ry, rz` are solid), one index space
// of (nx+1)(ny+1)(nz+1) nodes for every array (a cell (i,j,k) and its three lower faces share the index).
typedef struct LqGrid {
    int nx, ny, nz;
    int rx, ry, rz;
    int sx, sy, sz;
    size_t nodes;
    int bx, by, bz;
    float h;
    vec3 origin;
} LqGrid;

static inline size_t lq_idx(const LqGrid* g, int i, int j, int k) { return (size_t)i + (size_t)g->sx * ((size_t)j + (size_t)g->sy * (size_t)k); }
// The sort key of a cell: block-major, then the cell inside the block
static inline uint32_t lq_cell_key(const LqGrid* g, int i, int j, int k) {
    uint32_t b = (uint32_t)((i >> 3) + g->bx * ((j >> 3) + g->by * (k >> 3)));
    return b * LQ_BLOCK_CELLS + (uint32_t)((i & 7) | ((j & 7) << 3) | ((k & 7) << 6));
}

// A floating body seen by the liquid during a frame: the pressure's force (mean over the substeps), where it acts, the
// liquid's mean velocity next to it, its waterline area and its volume (cells)
typedef struct LqBody {
    vec3 force, point, fluid_vel;
    float area, volume;
    vec3 f_acc, p_acc, u_acc; // accumulators (lq_body_forces_begin / lq_body_forces / lq_body_forces_end)
    float w_acc, u_w, t_acc, wet_acc, area_acc;
    float wet;            // the wetted fraction of its surface (0 in the air)
} LqBody;

// Particles (struct of arrays)
typedef struct LqParticles {
    int count, cap;
    float *px, *py, *pz;
    uint32_t* id;
    float *vx, *vy, *vz;
    float* c;        // 9 per particle: the APIC affine velocity, row-major C[a][b] = dv_a / dx_b
    float* visc;     // kinematic viscosity (m^2/s)
    float* age;      // seconds since birth
    float* life;     // seconds left (< 0: forever)
} LqParticles;

// Whitewater (spray / foam / bubbles)
typedef enum LqWwType { LQW_SPRAY = 0, LQW_FOAM = 1, LQW_BUBBLE = 2 } LqWwType;
typedef struct LqWhitewater {
    int count, cap;
    float *px, *py, *pz;
    float *vx, *vy, *vz;
    float* life;
    uint8_t* type;
} LqWhitewater;

// Adhesion of the sticky effectors (session C): the drag toward the effector's velocity (1/s) and the pull toward it
// (m/s^2) at adhesion 1, within LQ_ADH_BAND cells of its surface. The same numbers in shaders/liquid.comp.
#define LQ_ADH_DRAG 30.0f
#define LQ_ADH_PULL 15.0f
#define LQ_ADH_BAND 2.0f

// A frame's emitters and solids, voxelized on the CPU from the evaluated meshes (liquid.c).
typedef struct LqSources {
    uint8_t* solid;      // per cell: 1 solid (an effector or outside the domain)
    float* sphi;         // per cell: the solids' signed distance (m, < 0 inside; +large far)
    float* svel[3];      // per face: the solid's velocity (x faces: [0]...)
    int16_t* flow;       // per cell: -1 none, else the flow's index (LqFlow)
    float* fvel[3];      // per cell: the inflow's velocity
    int16_t* body;       // per cell: -1, else the effector object index of a buoyant body (two-way coupling)
    uint64_t key;        // what they were voxelized from (the objects' matrices, meshes, settings): same key, same grids
    int body_cells;      // cells of floating bodies (two-way coupling)
    float* sadh;         // per cell: adhesion of a sticky effector next to it (0..1; 0 inside solids and far away)
    float* sadv[3];      // per cell: that effector's velocity (what the clinging liquid goes along with)
    bool any_adh;        // some cell has adhesion (the forces pass skips it otherwise)
} LqSources;

typedef struct LqFlow {
    int object;
    uint8_t behavior;    // LiquidFlowBehavior
    float viscosity, lifetime;
} LqFlow;

// The pressure solve's multigrid levels (level 0 = the grid)
typedef struct LqLevel {
    int nx, ny, nz;      // cells
    int sx, sy;          // index strides (level 0: the grid's node space)
    size_t n;
    uint8_t* type;       // LqCell (level 0: the grid's)
    float *x, *b, *r;
    float* d;            // the operator's diagonal (level 0: the grid's, with 1/theta)
} LqLevel;

typedef struct LqStepStats {
    int substeps;
    int cg_iterations;   // the last substep's
    float cg_residual;
    int fluid_cells;
    float max_speed;
    double ms_sort, ms_p2g, ms_pressure, ms_g2p, ms_total;
    float last_dt;       // the last substep's (the bodies' forces read its pressure)
} LqStepStats;

// The CPU solver's state
typedef struct LqSim {
    LqGrid g;
    LiquidSettings set;  // the domain's settings the state was made with
    vec3 gravity;        // m/s^2 (the scene's, or zero)
    float fps;
    LqParticles p;
    LqWhitewater ww;
    uint32_t next_id;
    int frame;           // the frame the state is at
    int64_t step_index;  // substeps since the start (the emission's seeds)
    // grid arrays (nodes)
    float* u[3];
    float* uold[3];
    float* wsum[3];
    int32_t* cell_start; // nx*ny*nz + 1 (by cell key)
    int32_t* cnt;        // per cell (index space)
    uint8_t* type;
    float* phi;
    float* cvisc;
    float *pr, *rhs, *cr, *cz, *cd, *cq; // CG
    float* diag;         // per fluid cell: the operator's diagonal (with 1/theta)
    float* theta[3];     // per face: the free surface fraction (1 inside)
    uint8_t* valid[2];   // extrapolation marks
    LqLevel mg[LQ_MG_LEVELS];
    int mg_levels;
    LqSources src;
    LqFlow* flows;
    int flow_count, flow_cap;
    bool geometry_done;  // the Geometry flows filled the domain
    // scratch of the sort
    uint32_t* key;
    int32_t* order;
    LqParticles tmp;
    LqStepStats stats;
    // two-way coupling: each floating body (by effector object), averaged over the frame's substeps
    struct LqBody* bodies;
    float* btri;         // the floating bodies' triangles in world space (9 floats each) and their body (the pressure's integral)
    int* btri_body;
    int nbtri, cap_btri;
    int body_cap;
    struct LqWwScratch* wws; // liquid_whitewater.c's binned cells
} LqSim;

// --- liquid_solver.c (CPU) ---------------------------------------------------------------------------------------------
bool lq_grid_make(LqGrid* g, vec3 lo, vec3 hi, int resolution);
bool lq_sim_alloc(LqSim* s);          // the grid arrays for s->g
void lq_sim_free(LqSim* s);
bool lq_particles_reserve(LqParticles* p, int count);
void lq_particles_free(LqParticles* p);
bool lq_ww_reserve(LqWhitewater* w, int count);
void lq_ww_free(LqWhitewater* w);
// One frame: the substeps (CFL), emission and outflow of the sources (s->src, voxelized for this frame).
void lq_sim_step_frame(LqSim* s);
// The initial state at the start frame: the Geometry flows' cells filled (and the inflows of the first frame).
void lq_sim_seed(LqSim* s);
// Emits the particles of the flows of kind (geometry: once; inflow: every substep) into empty flow cells.
void lq_emit(LqSim* s, bool geometry);
// The cells' types and densities from the particles (sorting them): the surface and the tests read it
void lq_sort_particles(LqSim* s);
float lq_max_speed(const LqSim* s);
// Divergence of the grid velocity at a fluid cell (1/s), after a step (tests)
float lq_cell_divergence(const LqSim* s, int i, int j, int k);
uint64_t lq_state_hash(const LqSim* s);

// --- liquid_gpu.c ------------------------------------------------------------------------------------------------------
bool lq_gpu_upload(LiquidGpu* gpu, uint32_t uid, LqSim* s);
bool lq_gpu_step_frame(LiquidGpu* gpu, uint32_t uid, LqSim* s);
bool lq_gpu_read_particles(LiquidGpu* gpu, uint32_t uid, LqSim* s);
bool lq_gpu_display(LiquidGpu* gpu, uint32_t uid, const LqSim* s, int max, uint8_t color_by, float* pos, float* val, int* count);
struct LqSurface;
bool lq_gpu_surface(LiquidGpu* gpu, uint32_t uid, const LqSim* s, struct LqSurface* out);
// S2: the colliders of the next lq_gpu_step_frame as signed distance grids made on the GPU, stamped into the solid
// grids after the upload of what the CPU voxelized (all NULL: none). Not owned: they must live until the step.
struct SdfDevice;
struct SdfSet;
struct SdfStamp;
void lq_gpu_set_sdf(LiquidGpu* gpu, uint32_t uid, struct SdfDevice* dev, struct SdfSet* set, struct SdfStamp* stamp);
void lq_gpu_forget(LiquidGpu* gpu, uint32_t uid);
bool lq_gpu_supported(LiquidGpu* gpu, const LqSim* s);

// --- liquid_surface.c --------------------------------------------------------------------------------------------------
// The liquid's surface mesh of the particles (Zhu & Bridson's SDF on a grid mesh_scale times finer, smoothed, surface
// nets, Taubin relaxation): quads with shared vertices and smooth normals.
typedef struct LqSurface {
    int vert_count, quad_count;
    float* pos;          // 3 per vertex, world
    float* nrm;          // 3 per vertex
    uint32_t* quads;     // 4 per quad
} LqSurface;
void lq_surface_free(LqSurface* m);
void lq_surface_relax(LqSurface* m, int passes); // Taubin passes over the quads' edges
// From particle positions (any order) inside the grid g.
bool lq_surface_build(const LqGrid* g, const LiquidSettings* set, const float* px, const float* py, const float* pz, int count,
                      LqSurface* out);
// The level set of the particles (the surface's SDF, < 0 inside) as a VolumeGrid "surface" (render, VDB).
struct VolumeGrid;
bool lq_surface_levelset(const LqGrid* g, const LiquidSettings* set, const float* px, const float* py, const float* pz, int count,
                         struct VolumeGrid* out);
// Surface nets of a level set (< 0 inside) or a density (> 0.5 inside) grid, in world space (VDB import).
bool lq_surface_from_grid(const struct VolumeGrid* g, int relax, LqSurface* out);
// The surface's point attributes from the particles within `radius` of each vertex (weights (1 - d²/r²)³): the
// liquid's velocity (3 per vertex, world m/s) and age (s), and the foam (0..1, the foam whitewater near the vertex;
// w may be NULL). A vertex with no particle near gets 0.
bool lq_surface_attrs(const LqSurface* m, const LqParticles* p, const struct LqWhitewater* w, float radius, float* vel,
                      float* age, float* foam);

// --- liquid_whitewater.c ---------------------------------------------------------------------------------------------
// The liquid's particles (positions and velocities) the whitewater is made from.
typedef struct LqWwInput {
    const float *px, *py, *pz, *vx, *vy, *vz;
    int count;
} LqWwInput;
// One frame of the whitewater (dt seconds): the old ones move and age, the dead go, the new ones are emitted.
void lq_whitewater_frame(LqSim* s, const LqWwInput* in, float dt, int frame);
void lq_ww_scratch_free(LqSim* s);
// GPU: the particles' positions and velocities read back into out (px..vz, count; no sort)
bool lq_gpu_read_pv(LiquidGpu* gpu, uint32_t uid, LqParticles* out);
// The same with the ages (out->age)
bool lq_gpu_read_pva(LiquidGpu* gpu, uint32_t uid, LqParticles* out);
// S16: one frame of the whitewater on the GPU, from the solver's particles there (shaders/liquid_ww.comp; the same
// method as lq_whitewater_frame). Nothing of the liquid is read back: s->ww gets the result's positions (quantized to
// the cache's box) and types, the exact state stays on the GPU (lq_gpu_read_particles brings it along). False: not done
// (the caller falls back to the CPU).
bool lq_gpu_ww_supported(LiquidGpu* gpu);
bool lq_gpu_ww_frame(LiquidGpu* gpu, uint32_t uid, LqSim* s, float dt, int frame);
// The last frame's time (wall clock: the passes and the counters; the result's copy for the cache) and whether the
// emission was cut by the buffers (they grow for the next frame).
void lq_gpu_ww_last(const LiquidGpu* gpu, double* ms, double* ms_read, bool* truncated);
// liquid.c: the domain's exact state at frame (simulated there from the live state or a checkpoint; a baked domain's
// frames stay as they are), its particles on the CPU. NULL outside the cache range.
const LqSim* lq_domain_state_at(struct Scene* s, int domain_object, int frame);
// liquid_io.c: a PLY's vertices (x y z and the velocity when present) as particles.
bool lq_ply_read_points(const char* path, LqParticles* out, bool* has_velocity, char* err, int cap);
void liquid_profile_print(void); // the scene-level times since the last call (tests, LQ_SCENE_PROF)
void liquid_profile_reset(void);
// liquid_solver.c: the pressure's force on each floating body (s->body_force / body_point) from s->pr and s->type of the
// substep that took dt (the GPU solver reads them back after its last substep).
void lq_body_forces_begin(LqSim* s);
void lq_body_forces(LqSim* s, float dt); // one substep (its pressure and velocities), accumulated
void lq_body_forces_end(LqSim* s);
