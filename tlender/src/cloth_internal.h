// The solver's internals shared by cloth_solver.c (CPU, detection) and cloth_gpu.c (the iterations on the GPU).
#pragma once
#include "cloth_solver.h"

#include "kernel/cloth_layout.h" // CVF_* (the vertex flags), the data layout

#define CLOTH_STRAIN_MAX 1.35f // the longest a limited edge may get (times its rest length; ck_strain_vertex)
#define CLOTH_STRAIN_MAX_ROPE 1.05f // the same for a rope's stretch springs (a rope hardly stretches)
#define CLOTH_STRAIN_PASSES 8  // the strain limit's Gauss-Seidel passes per substep (CPU and GPU; 4 left a flag's whipping edge at 2.3 times)
#define CLOTH_STRAIN_PASSES_LINES 16 // a rope's passes after the iterations (a chain: the correction travels a vertex per pass)
#define CLOTH_STRAIN_STIFF_HINGE 0.25f // edges at hinges this close to their stable maximum are not limited (strain_limits_for)
int cloth_strain_passes(const ClothSim* s); // the strain limit's passes after a substep's iterations (0: off)

// A soft body cluster (shape matching): its members and their rest offsets from the rest centroid.
typedef struct ClothCluster {
    int start, count;  // into ClothSim.cl_members / cl_rest
    float mass;
} ClothCluster;

struct ClothSim {
    int n;
    // The kernel's buffers (vec4: see kernel/cloth_kernel.h)
    vec4 *x, *xt, *y, *tgt, *smg;
    float* fd;
    int fd_count, fd_cap, fd_static; // the parameters, triangles, hinges, springs and bounds; contacts follow
    int fd_bound_at;  // the per-vertex bounds' section
    uint32_t* ix;
    int ix_count, ix_cap, ix_static; // the triangle / hinge / spring lists; contact lists follow
    int tri_count, hinge_count, spring_count;
    int fd_spr_at;    // the first spring record in fd (the sewing ones first, in the description's order)
    int sew_count;    // sewing springs kept (cloth_sim_sew_enable)
    bool static_dirty; // the static part of fd changed (a weld turned on or off): the GPU takes it again
    int contact_count, self_count;   // contacts (collider, self) the last substep found
    volatile int32_t contacts_found; // collider contacts the last substep's detection kept
    // Per vertex
    vec3* pos;        // positions out (vec3 copy of x)
    vec3* vel;
    vec3* a_prev;     // the last substep's acceleration (VBD's adaptive initialization)
    vec3* rest;
    vec3* rest_shrunk; // rest positions for the self collision's rest distance test
    float* mass;
    float* pin;
    uint8_t* vflag;
    float* pin_k;     // soft pin stiffness (0 none)
    // Topology
    uint32_t (*tri)[3];
    uint32_t (*edge)[2];
    int edge_count;
    uint32_t* v_edge_start; // vertex -> incident edges (CSR)
    uint32_t* v_edge;
    uint32_t* v_tri_start;  // vertex -> incident triangles
    uint32_t* v_tri;
    // Colors: the free vertices of color c are color_vert[color_start[c] .. color_start[c + 1])
    int color_count;
    int* color_start;
    int* color_vert;
    ClothMaterial mat;
    float rest_volume;
    float press_G;    // sum over the vertices of |volume gradient|^2 / mass at rest (the pressure's stable gain)
    float avg_edge;
    float mass_avg;
    float stiff_per_mass; // the largest elastic stiffness per kg of a vertex (the substeps it needs: cloth_sim_auto_substeps)
    float kstiff_avg;     // the mean elastic stiffness of a vertex (the self contacts' stiffness)
    // Soft body clusters
    ClothCluster* cl;
    int cl_count;
    int* cl_members;
    vec3* cl_rest;
    float (*cl_q)[4];     // each cluster's rotation (warm start of the polar decomposition)
    mat4* cl_frame;       // its rotation and center of mass this iteration
    uint32_t* vcl_start;  // vertex -> its member entries
    uint32_t* vcl;
    float* cl_weight_sum;
    // Scratch
    vec3* a_ext;          // the frame's external acceleration per vertex
    vec4* xnew;           // a color's new positions before they are committed
    vec4 *xk, *xk1;       // the last two iterates (Chebyshev acceleration)
    bool first_frame;     // no acceleration yet: the initial guess takes the external one whole
    float* hinge_k;       // per hinge: the stiffness asked (fd keeps the one used: at most the stable one)
    float* hinge_kmax;    // per hinge: the stable maximum times h^2 (CLOTH_HINGE_STABLE m / |grad theta|^2)
    float hinge_h;        // the substep the hinges' stiffness was set for
    float* strain_lmax;   // per strain limit item (the CKP_STRAIN lists): its limit; fd keeps the one used (unlimited at a
                          // hinge as stiff as the substep allows: strain_limits_for)
    int strain_items;
    // Self collision: the vertices' hash grid of the substep (buckets sg_buckets: starts sg_start[buckets + 1], the
    // vertices by bucket sg_vert[n]); the GPU keeps its own
    bool self_active;
    uint32_t sg_buckets;
    uint32_t* sg_start;
    uint32_t* sg_vert;
    uint32_t* sg_key;
    volatile int32_t self_found;
    struct ClothGpu* gpu;
    bool gpu_failed;
    bool gpu_state_valid; // the GPU holds this state (positions, velocities): the next frame starts from it
    double last_gpu_ms;
};

// cloth_gpu.c: the frame's substeps on the GPU (the buffers of s after the detection, the targets and the external
// accelerations of in); the positions and velocities come back to s. False when the GPU can't (the CPU does it).
bool cloth_gpu_frame(ClothSim* s, const ClothStepInput* in, int substeps, int iterations);
void cloth_gpu_release(ClothSim* s);
