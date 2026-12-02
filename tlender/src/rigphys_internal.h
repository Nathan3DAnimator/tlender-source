// Private parts of the rig physics (rigphys_*.c).
#pragma once
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"
#include "physics.h"
#include "rigphys.h"
#include "scene.h"
#include "skin.h"

// --- A per-frame cache (both the dynamics and the tissue keep one) ---
typedef struct RpFrame {
    uint64_t hash;   // the inputs of the frame (animated poses, colliders): a different hash makes it outdated
    float* st;       // the state at the end of the frame (NULL: not simulated)
    uint8_t baked;
} RpFrame;

typedef struct RpCache {
    int start;       // first frame
    int count;
    RpFrame* f;
    int nfloat;      // floats per state
    bool baked;
} RpCache;

void rpc_init(RpCache* c, int start, int nfloat);
void rpc_free(RpCache* c);
RpFrame* rpc_at(RpCache* c, int frame);              // NULL outside (grows up to frame)
const RpFrame* rpc_at_c(const RpCache* c, int frame); // NULL when not there
bool rpc_store(RpCache* c, int frame, uint64_t hash, const float* st);
void rpc_truncate(RpCache* c, int frame);              // forgets frame and the ones after (not baked ones)
int rpc_last_contiguous(const RpCache* c);             // last frame stored without a gap from the start (start - 1)
int rpc_frames(const RpCache* c);
size_t rpc_memory(const RpCache* c);

// --- Collider meshes: world space triangles with a refitted BVH over the motion of a frame ---
typedef struct RpNode {
    float lo[3], hi[3];
    int left;       // internal: first child (left + 1 the second); leaf: first triangle in RpCollider.order
    int count;      // leaf: triangles; 0: internal
    uint64_t skip;  // AND of the triangles' masks (a group bit set: every triangle below ignores that group)
} RpNode;

typedef struct RpCollider {
    int object;
    bool own;                 // deformed by the simulated armature (skinned here with the animated pose)
    uint32_t nv, nt;
    uint32_t* tri;            // 3 vertex indices per triangle
    uint64_t* mask;           // per triangle: the chain groups that ignore it
    uint32_t* order;          // triangles in leaf order
    RpNode* node;
    int nnode;
    vec3* p0;                 // world positions at the start of the frame
    vec3* p1;                 // and at its end
    SkinTables skin;          // own: the influences (built with the layout)
    uint64_t skin_key;
    bool have_prev;
} RpCollider;

// Builds the BVH over the current positions p1 (nodes keep the masks); false without memory.
bool rpcol_build(RpCollider* c);
// The bounds of every node again over p0 and p1 (the swept triangles).
void rpcol_refit(RpCollider* c);
void rpcol_free(RpCollider* c);
// The closest point of the colliders' triangles (positions at time t of the frame) to p within maxd, among those that
// don't ignore group bit g. True when one is closer than maxd: *q the point, *n the triangle's normal.
bool rpcol_closest(const RpCollider* c, vec3 p, float maxd, uint64_t gbit, float t, vec3* q, vec3* n, float* dist);

// --- Dynamics of one armature object ---
typedef struct DynRt {
    char name[64];           // the armature object (by name: survives reordering)
    int object;
    uint64_t setup_key;      // bones, settings, colliders' topology: a change rebuilds it
    int nb;
    int* order;              // the bones whose pose the simulation writes, parents first
    int norder;
    signed char* role;       // per bone: 0 untouched, 1 follows a simulated parent, 2 simulated
    int* dyn;                // per bone: its index in the state (-1)
    int ndyn;
    int* root;               // per bone: its slot of the roots' frames (-1): the bones written with no written parent
    int nroot;
    int* chain;              // the written bones of each root's chain, parents first: chain[chain_start[r] .. chain_start[r + 1])
    int* chain_start;
    uint8_t* group;          // per bone: chain group (0..63)
    int ngroups;
    int* obst;               // per simulated bone: obst[obst_start[d] .. obst_start[d + 1]) the bones its capsule meets
    int* obst_start;
    mat4* anim;              // per bone: the animated pose (armature space)
    mat4* written;           // per bone: what the simulation wrote last
    bool* has_written;
    // live state: per simulated bone tail x, previous tail xp, head h (world); per root its world matrix (pos, quat,
    // scale)
    float* state;
    int nstate;
    int live;                // the frame of the live state (INT_MIN: none)
    RpCache cache;
    RpCollider* col;
    int ncol;
    PhysWorld world;         // force fields
    bool world_ok;
    double ms;
    int shown;               // the frame shown last
} DynRt;

// --- Muscles & Fat of one mesh object ---
typedef struct TisRegion {
    int bone;                // deform bone
    int child;               // the bone whose bend contracts the muscle (-1)
    float muscle, fat;       // from the bone (and the modifier)
    vec3 side_loc;           // the muscle's side, bone space (unit, across)
    vec3 center_loc;         // the fat's center, bone space
    float radius;            // the fat region's radius (m, armature units)
    vec3 child_rest_dir;     // the child's Y in this bone's rest frame
} TisRegion;

typedef struct TisRt {
    char name[64];
    int object;
    int arm_object;
    uint64_t table_key;      // weights, bones, settings, rel: a change rebuilds the tables
    int nreg;
    TisRegion* reg;
    uint32_t nv;
    uint32_t* vstart;
    SkinTissueEnt* ent;
    uint32_t nent;
    float* mats;             // 24 per region, this frame (mesh object space)
    uint64_t frame_key;
    bool any_fat;
    // jiggle: per region x[3] v[3] anchor[3] (world)
    float* state;
    int nstate;
    int live;
    uint64_t sim_key;
    RpCache cache;
    double ms;
} TisRt;

typedef struct RigPhysRt {
    struct Scene* scene;
    DynRt** dyn;
    int ndyn, dyn_cap;
    TisRt** tis;
    int ntis, tis_cap;
    bool busy;               // catching up (no nested jumps)
} RigPhysRt;

RigPhysRt* rp_runtime(const struct Scene* s, bool create);
DynRt* rp_dyn_find(const RigPhysRt* rt, int object);
TisRt* rp_tis_find(const RigPhysRt* rt, int object);

// rigphys_dyn.c
void dyn_free(DynRt* d);
// One evaluation of an armature object's dynamics at the scene's frame (restores, steps or resets).
void dyn_evaluate(struct Scene* s, DynRt* d);
bool dyn_setup_valid(const struct Scene* s, DynRt* d); // rebuilds the setup when the key changed; false: nothing to do
int dyn_first_missing(const struct Scene* s, DynRt* d, int frame); // INT_MAX when frame is shown as it is
void dyn_restore_animated(struct Scene* s, DynRt* d); // the animated poses back (dynamics off)
uint64_t rp_hash(uint64_t h, const void* p, size_t n);

// rigphys_tissue.c
void tis_free(TisRt* t);
void tis_evaluate(struct Scene* s, TisRt* t);
int tis_first_missing(const struct Scene* s, TisRt* t, int frame);
