// Crowds (the Crowd workspace): a node tree per scene (Scene.crowd_tree, a plain NodeTree like the simulation nodes'),
// whose Crowd Simulation nodes each make a crowd of agents: characters (an armature with its meshes and actions) and
// objects of several types mixed by weight, spread over an area, a mesh or along a curve, kept on the ground, moving
// toward a target, along a path or in a direction, avoiding each other, the repellers and the walls, each type
// animated by its own crowd anim graph (an AnimGraph of the scene: idle / walk / run states, transitions by speed, a
// blend space by speed) with root motion that carries the agent forward without ever snapping back at a loop.
//
// The graph (Houdini's crowd solver / Golaem / Unreal's Mass, made again: nothing of them is used):
//   Agent type <- Crowd anim graph            (one per type: the AnimGraph and how the playback follows the speed)
//   Agent types, Distribute, Ground, Behaviors (Movement, Avoid each other, Repeller, Walls and obstacles)
//     -> Crowd Simulation (a crowd: its frames, cache and bake; drawn in the viewport, rendered by the path tracers)
// The flow sockets (SOCK_SHADER with a CrowdFlowKind) only join sockets of the same kind.
//
// What lives where: the nodes hold the settings, the scene the "where" (the character, the ground, the target, the
// path, the repellers and walls are objects of the scene, named in Node.image). Nothing is written into the scene: a
// crowd is runtime data (the agents of each frame, the pose cache of each type), made again from the tree.
//
// Runtime, per crowd: the agents simulated frame by frame from the start frame (deterministic) and every frame kept
// (the timeline's cache bar), registered as the simulation type "CROWD" (sim.h: playing advances it, a jump catches
// up, Bake fills the range). Per agent type: the pose cache, every frame of every clip its graph plays, skinned on
// the CPU once (the vertices of each mesh in the agent's space, in place: the root's horizontal motion taken out and
// kept as the clip's root motion). A frame of an agent is its place, heading, scale, color and up to CROWD_POSE_SAMPLES
// weighted (clip, time) samples: the viewport blends the cached vertices on the GPU (crowd_gpu.c), the render makes the
// same meshes on the CPU (crowd_render.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"
#include "nodes.h"

struct Scene;
struct Mesh;

typedef enum CrowdNodeType {
    CROWD_NODE_AGENT = CROWD_NODE_FIRST, // Agent type: a character (an armature) or an object, its share and variation
    CROWD_NODE_ANIMGRAPH,   // Crowd anim graph: the AnimGraph of an agent type (its states, blends and clips)
    CROWD_NODE_DISTRIBUTE,  // where the agents start: an area, a mesh's surface, along a curve
    CROWD_NODE_GROUND,      // the terrain the agents stand and walk on
    CROWD_NODE_MOVE,        // Movement: a direction, a target, a path or wandering; speeds
    CROWD_NODE_AVOID,       // Avoid each other (predictive avoidance and separation)
    CROWD_NODE_REPELLER,    // an object no agent starts in and every agent steers around
    CROWD_NODE_OBSTACLES,   // Walls and obstacles: rays into the scene's meshes
    CROWD_NODE_SIM,         // Crowd Simulation: a crowd
    // 0.11 (appended: the saved trees keep their type numbers)
    CROWD_NODE_NAVMESH,     // Navmesh: the walkable ground as a grid, flow fields to the goals around walls and relief
    CROWD_NODE_NAVGOAL,     // Navigation goal: a point or a region the agents walk to through the navmesh
    CROWD_NODE_NAVREGION,   // Navigation region: an area that costs more to cross, or that no agent enters
    CROWD_NODE_FOOTIK,      // Foot IK: the feet planted on slopes and steps, the hips lowered
    CROWD_NODE_MATVAR,      // Material variation: per agent the colors of one material (skin, clothes, hair...)
    CROWD_NODE_FLEE,        // Flee danger (S28a): the agents run from the fire and the water of the scene's simulations
    CROWD_NODE_END
} CrowdNodeType;
#define CROWD_NODE_TYPE_COUNT (CROWD_NODE_END - CROWD_NODE_FIRST)

// The kinds of the flow sockets (SocketDef.kind), apart from the simulation nodes' (simnodes.h SimFlowKind).
typedef enum CrowdFlowKind {
    CROWDF_AGENT = 32,
    CROWDF_ANIM,
    CROWDF_DIST,
    CROWDF_GROUND,
    CROWDF_BEHAVIOR,
    CROWDF_MATVAR,     // Material variation -> Agent type
    CROWDF_END
} CrowdFlowKind;

// What a node's Node.image names (crowd_node_name_kind).
typedef enum CrowdNodeName {
    CROWDN_NONE = 0,
    CROWDN_OBJECT,     // an object of the scene (agent, ground, emitter, target / path, repeller)
    CROWDN_GRAPH,      // an AnimGraph of the scene
    CROWDN_COLLECTION, // a collection ("" = every visible mesh that isn't the ground, an agent or a repeller)
    CROWDN_MATERIAL,   // a material of the scene (Material variation)
    CROWDN_PATH,       // a folder (the Crowd Simulation's disk cache; "" = "//crowd_cache" next to the .tlend)
} CrowdNodeName;

// Menus of the nodes (the values of their SOCKF_MENU settings)
enum { CROWD_AXIS_PX = 0, CROWD_AXIS_NX, CROWD_AXIS_PY, CROWD_AXIS_NY, CROWD_AXIS_PZ, CROWD_AXIS_NZ };
enum { CROWD_DIST_AREA = 0, CROWD_DIST_MESH, CROWD_DIST_CURVE };
enum { CROWD_FACE_RANDOM = 0, CROWD_FACE_MOVE, CROWD_FACE_AXIS, CROWD_FACE_CURVE };
enum { CROWD_MOVE_DIRECTION = 0, CROWD_MOVE_TARGET, CROWD_MOVE_PATH, CROWD_MOVE_WANDER };
enum { CROWD_SHAPE_SPHERE = 0, CROWD_SHAPE_BOX };
enum { CROWD_AVOID_ORCA = 0, CROWD_AVOID_FORCES };          // Avoid each other: ORCA (RVO2) or the predictive forces
enum { CROWD_GOAL_NEAREST = 0, CROWD_GOAL_WEIGHT };         // Navmesh: which goal an agent walks to
enum { CROWD_ARRIVE_STOP = 0, CROWD_ARRIVE_WANDER };        // Navigation goal: what the agents do there
enum { CROWD_REGION_COST = 0, CROWD_REGION_BLOCK };         // Navigation region
enum { CROWD_MV_HSV = 0, CROWD_MV_SKIN, CROWD_MV_HAIR, CROWD_MV_PALETTE }; // Material variation

const NodeDef* crowdnode_def(int type);
const NodeDef* crowdnode_def_by_idname(const char* idname);
int crowdnode_add_list(const NodeDef** out, int cap); // the Add menu's order
void crowdnode_init_defaults(Node* n);
bool crowdnode_input_available(const Node* n, int sock);
bool crowdnode_type_supported(int type);
const char* crowdnode_description(int type); // msgid: a short sentence (tooltips, the manual)
int crowdnode_name_kind(int type);           // CrowdNodeName
uint32_t crowdnode_flow_color(int kind);     // ImU32 of a flow kind (sockets and links)
// A setting of a node by its socket name ("count"): the value, def when the node has no such socket.
float crowdnode_value(const Node* n, const char* name, float def);
bool crowdnode_set_value(Node* n, const char* name, float v);
int crowdnode_input(int type, const char* name); // socket index, -1
// The tree the scene keeps, made when missing (empty); NULL without memory.
NodeTree* crowdtree_ensure(struct Scene* s);
// A hash of the tree's settings, names and links (not the nodes' places nor the selection).
uint64_t crowdtree_hash(const NodeTree* t);
// Names changed in the scene (scene_rename_object): the nodes follow.
void crowdtree_object_renamed(struct Scene* s, const char* old_name, const char* new_name);

// --- A crowd as the solver reads it (crowd_compile) -------------------------------------------------------------------
#define CROWD_MAX_TYPES 16
#define CROWD_MAX_REPELLERS 32
#define CROWD_POSE_SAMPLES 4
#define CROWD_MAX_MATVARS 8
#define CROWD_MAX_GOALS 8
#define CROWD_MAX_REGIONS 16

// A Material variation node of an agent type: how the colors of one material change per agent.
typedef struct CrowdMatVarDesc {
    int material;             // Scene.materials, -1: every slot without a variation of its own
    int mode;                 // CROWD_MV_*
    float hue, sat, val;      // the random spread: hue turn (fraction of the circle), saturation and value (x 1 +- v)
    float mix;                // how much of the palette's color replaces the material's (skin, hair, palette)
    float colors[4][3];       // the palette (linear)
    int ncolors;
    uint32_t seed;
} CrowdMatVarDesc;

typedef struct CrowdTypeDesc {
    int node;                 // its Agent type node
    int object;               // the character (armature) or object, -1: missing
    float weight;             // share among the types
    float scale_min, scale_max;
    float speed_mult;
    float color_var, hue_var; // value and hue variation (0..1)
    float time_offset;        // seconds of random offset of the animations
    int forward, up;          // CROWD_AXIS_*
    float radius;             // personal radius (m)
    bool root_motion;
    int graph;                // its crowd anim graph (Scene.graphs), -1: none (rest pose, or a prop)
    float rate_min, rate_max; // the playback's rate range when it follows the speed
    bool fit_speed;           // the playback follows the agent's speed (the feet don't slide)
    CrowdMatVarDesc mv[CROWD_MAX_MATVARS];
    int mv_count;
} CrowdTypeDesc;

typedef struct CrowdGoalDesc {
    int object;
    float weight, radius;     // radius 0: the object's footprint (a mesh: its faces seen from above)
    int arrive;               // CROWD_ARRIVE_*
} CrowdGoalDesc;

typedef struct CrowdRegionDesc {
    int object;
    int mode;                 // CROWD_REGION_*
    float cost;               // x the cost of crossing a cell (mode COST)
} CrowdRegionDesc;

typedef struct CrowdRepelDesc {
    int object;
    int shape;                // CROWD_SHAPE_*
    float radius;             // 0: the object's size
    float margin, strength;
    bool no_spawn, steer;
} CrowdRepelDesc;

typedef struct CrowdDesc {
    int sim_node;
    int start, end, substeps;
    uint32_t seed;
    bool show_viewport, show_render;
    float display;            // share of the agents drawn in the viewport (0..1)
    CrowdTypeDesc types[CROWD_MAX_TYPES];
    int type_count;
    // Distribute
    int dist_mode, dist_object, count, facing;
    float spacing, width;
    vec3 center, size;
    float facing_angle;
    // Ground
    int ground;               // object, -1: none (z of the start)
    float ground_align, ground_offset, step_height;
    // Movement
    bool has_move;
    int move_mode, move_object;
    float speed, speed_var, run_share, run_speed, accel, turn, arrive, wander;
    vec3 direction;
    // Avoid each other
    bool has_avoid;
    int avoid_method;         // CROWD_AVOID_*
    float neighbor_dist, horizon, avoid_strength, separation;
    int max_neighbors;
    // Navmesh, its goals and regions
    bool has_nav;
    float nav_cell, nav_radius, nav_slope, nav_step, nav_height, nav_wall_cost, nav_wall_dist, nav_pad;
    bool nav_repellers;
    int goal_choice;          // CROWD_GOAL_*
    CrowdGoalDesc goals[CROWD_MAX_GOALS];
    int goal_count;
    CrowdRegionDesc regions[CROWD_MAX_REGIONS];
    int region_count;
    // Foot IK (the ground under each foot is found by the simulation; the legs solved where the agents are drawn)
    bool has_ik;
    float ik_weight, ik_pelvis, ik_align, ik_lift;
    // Flee danger (S28a; crowd_hazard.h): fire and water read from the gas and liquid simulations
    bool has_flee, flee_fire, flee_water;
    float flee_temperature, flee_depth; // what is dangerous: the gas's temperature, m of water over the ground
    float flee_distance;      // m around the danger from where the agents see it
    float flee_sense;         // 0..1 of the danger (1 at the threshold, fading over the distance) that starts the running
    float flee_speed;         // m/s while running away
    float flee_calm;          // s it keeps running after the danger is behind
    float flee_cost;          // x the navmesh's cost per unit of danger (the paths go around)
    // Repellers
    CrowdRepelDesc repel[CROWD_MAX_REPELLERS];
    int repel_count;
    // Walls and obstacles
    bool has_walls;
    char wall_coll[64];       // collection, "" = every visible mesh but the ground, the agents and the repellers
    float look_ahead, wall_margin, wall_strength, ray_height;
    char warning[160];        // the first problem found ("an agent type without object"), "" none
    // --- What only changes how the crowd is shown or kept (not its simulation: after `warning`, out of its key) ---
    float lod1, lod2;         // meters from the eye where the coarser meshes start (viewport)
    float imp_dist;           // where the impostors (cards seen from 16 angles) start; 0: never
    float ik_dist;            // the foot IK only nearer than this (viewport; the render always)
    bool nav_show, nav_flow;  // the navmesh and its flow drawn in the viewport
    bool disk;                // the bake goes to files (and is read back from them, no simulation)
    char cache_dir[256];      // the folder as the node names it ("" = "//crowd_cache")
} CrowdDesc;

// The crowd of a Crowd Simulation node as the solver reads it. False when the node isn't one.
bool crowd_compile(const struct Scene* s, const NodeTree* t, int sim_node, CrowdDesc* out);
int crowd_sim_nodes(const NodeTree* t, int* out, int cap); // the Crowd Simulation nodes, in order

// --- Pose cache of an agent type (crowd_anim.c) ---------------------------------------------------------------------
#define CROWD_MAX_PARTS 24
#define CROWD_MAX_CLIPS 24

typedef struct CrowdClip {
    int action;            // Scene.actions slot
    float start, end;      // action frames (end - start: one cycle)
    int first, count;      // its samples in the type's cache: one per action frame from start, count = frames + 1
    bool cyclic;
    bool root_motion;      // the root moves: in place in the cache, its motion in root[]
    float speed;           // the root's mean speed along +X of the agent (m/s, at the scene's fps)
    vec3* root;            // count: the root's offset (agent space, z 0) at each sample; NULL without root motion
} CrowdClip;

#define CROWD_MAX_SLOTS 8
#define CROWD_LODS 2      // coarser meshes after the full one (LOD 1 and 2)
#define CROWD_MAX_TINTS 8 // the colors an agent carries: one per distinct material of its type (the rest: the type's tint)
// Leg segments of the foot IK (CrowdPart.leg_seg): 0 the body (moves with the hips), then per leg thigh, shin, foot.
enum { CROWD_SEG_BODY = 0, CROWD_SEG_THIGH_L, CROWD_SEG_SHIN_L, CROWD_SEG_FOOT_L, CROWD_SEG_THIGH_R, CROWD_SEG_SHIN_R,
       CROWD_SEG_FOOT_R, CROWD_SEGS };
typedef struct CrowdPart {
    int object;            // the mesh object (materials, Object Info in the render)
    uint32_t corners;      // render vertices per sample (the mesh's rverts: one per face corner)
    uint32_t index_count;
    uint32_t* indices;     // triangles over the corners (the mesh's rindices), grouped by material slot
    float* vat;            // samples x corners x 6: position and normal in the agent's space
    float color[3];        // the viewport's color (its first material, else the object's)
    int slots;             // the groups of indices by material slot (the viewport draws each with its color)
    uint32_t slot_first[CROWD_MAX_SLOTS], slot_count[CROWD_MAX_SLOTS];
    float slot_color[CROWD_MAX_SLOTS][3];
    int slot_mat[CROWD_MAX_SLOTS];       // the scene material of each slot, -1
    uint8_t slot_tint[CROWD_MAX_SLOTS];  // its color among the agent's (CrowdTypeCache.tint_*), 255: the type's tint only
    // Foot IK: per corner the two leg segments (CROWD_SEG_*) weighing most on it and their weights (/ 255; the rest is
    // the body's). NULL: no legs (a prop) or nothing of the part on them.
    uint8_t* leg_seg;
    uint8_t* leg_w;
    // LOD: coarser triangle lists over the same corners (the corners clustered at rest), grouped by slot like indices
    uint32_t* lod_indices[CROWD_LODS];
    uint32_t lod_count[CROWD_LODS];
    uint32_t lod_slot_first[CROWD_LODS][CROWD_MAX_SLOTS], lod_slot_count[CROWD_LODS][CROWD_MAX_SLOTS];
} CrowdPart;

typedef struct CrowdTypeCache {
    uint64_t key;
    bool valid;
    int part_count;
    CrowdPart parts[CROWD_MAX_PARTS];
    int clip_count;
    CrowdClip clips[CROWD_MAX_CLIPS];
    int samples;           // sample 0: the rest pose, then the clips'
    vec3 bmin, bmax;       // every sample, agent space at scale 1
    float radius;          // of the bounds around the agent's origin
    uint32_t revision;     // bumped when built again (the GPU's copy follows it)
    size_t memory;
    double build_ms;
    // The agent's colors: one per distinct material (or the part's color without one) of the type's slots
    int tint_count;
    int tint_mat[CROWD_MAX_TINTS];         // scene material, -1: a slot without material
    float tint_base[CROWD_MAX_TINTS][3];   // its color (linear: the viewport's)
    // Legs (foot IK): the thigh, shin and foot bones of the left [0] and right [1] leg and their joints at every
    // sample (hip, knee, ankle, toe: agent space, in place like the vertices)
    bool legs;
    int leg_bone[2][3];
    float* joints;         // samples x 2 x 4 x 3
    float ankle_rest[2];   // the ankles' height at rest (a planted foot)
    struct CrowdImpostor* imp; // the impostor atlas (crowd_impostor.c), made when first drawn far away
} CrowdTypeCache;

// The clip index of an action in a type's cache, -1.
int crowd_type_clip(const CrowdTypeCache* c, int action);
// The vertices of one part at a pose (samples blended; each sample's time in its action's frames): positions and normals
// (corners x 3 each) in the agent's space.
typedef struct CrowdPose {
    int n;
    int16_t clip[CROWD_POSE_SAMPLES];  // clip index in the type's cache, -1: the rest pose
    float time[CROWD_POSE_SAMPLES];    // action frame
    float w[CROWD_POSE_SAMPLES];       // sums to 1
} CrowdPose;
void crowd_part_pose(const CrowdTypeCache* c, int part, const CrowdPose* p, float* pos, float* nrm);
// Sample index (in the type's cache) and blend toward the next for a clip at an action frame.
void crowd_clip_sample(const CrowdTypeCache* c, int clip, float time, int* s0, int* s1, float* t);
// Root offset of a clip at a time (agent space, z 0), its cycle unwrapped: the motion between two times is the
// difference (a time past the end continues by whole cycles: never a jump back).
vec3 crowd_clip_root(const CrowdTypeCache* c, int clip, float time);

// --- Simulation and runtime (crowd_sim.c) ---------------------------------------------------------------------------
// An agent at a frame (what is cached and drawn).
typedef struct CrowdAgentFrame {
    vec3 pos;              // world: the agent's origin (feet)
    float heading;         // radians about +Z (0: +X)
    float scale;
    float tilt[2];         // ground alignment: the up vector's x and y
    uint16_t type;
    uint16_t flags;
    uint32_t seed;         // its random numbers (color, Object Info's Random)
    float speed;           // m/s (the anim graph's "speed")
    CrowdPose pose;
    // Foot IK: the ground under each foot (left, right) against the ground under the agent (mm, world up) and its
    // normal's x and y (/ 10000); all 0 without the Foot IK node.
    int16_t foot[2];
    int16_t foot_n[2][2];
} CrowdAgentFrame;

// --- Foot IK (crowd_ik.c) -------------------------------------------------------------------------------------------
// An agent's legs solved on the ground under its feet: per leg segment a rigid move of the blended (FK) pose in the
// agent's space (rotation quaternion x y z w, then a translation). Segment 0 is the body (the hips lowered).
typedef struct CrowdLegIK {
    bool on;
    float q[CROWD_SEGS][4];
    float t[CROWD_SEGS][3];
} CrowdLegIK;
// The legs of an agent at its frame (desc: the Foot IK settings; weight scales it, 0..1). ik->on false when nothing moves.
void crowd_leg_ik(const CrowdTypeCache* c, const CrowdDesc* d, const CrowdAgentFrame* a, float weight, CrowdLegIK* ik);
// The pose's joints blended (hip, knee, ankle, toe of each leg, agent space): out 2 x 4 x 3.
void crowd_pose_joints(const CrowdTypeCache* c, const CrowdPose* p, float* out);
// Moves a part's posed vertices and normals (crowd_part_pose's) by the legs' IK.
void crowd_part_apply_ik(const CrowdTypeCache* c, int part, const CrowdLegIK* ik, float* pos, float* nrm);

typedef struct CrowdStats {
    int agents, types, frames_cached;
    size_t memory;         // cache + pose caches (bytes)
    double ms_step, ms_poses; // last frame simulated, pose caches built
    bool baked;
    int sim_frame;         // the last frame simulated (start - 1: none)
    char warning[160];
    // S28a: the dangers of the last simulated frame
    int fleeing;           // agents running away
    int fire_cells, water_cells; // dangerous cells of the hazard grid
    int gas_domains, liquid_domains; // simulations read
    double ms_hazard;      // reading them (wall clock)
} CrowdStats;

// The crowds of the scene, in the order of their Crowd Simulation nodes (crowd_count / crowd_at).
int crowd_count(const struct Scene* s);
// Frame `frame` of crowd i (simulated up to it when needed, unless the crowd is deferred: then what it has). NULL when
// nothing to show. *n: agents. The pointer is valid until the next call that changes the crowd.
const CrowdAgentFrame* crowd_frame(struct Scene* s, int i, int frame, int* n);
// The crowd's state at the scene's frame, as drawn / rendered now (crowd_evaluate keeps it).
const CrowdAgentFrame* crowd_current(const struct Scene* s, int i, int* n, const CrowdDesc** desc);
// The pose cache of type k of crowd i (built when missing or outdated). NULL when the type has no object.
const CrowdTypeCache* crowd_type_cache(struct Scene* s, int i, int k);
const CrowdTypeCache* crowd_type_cache_peek(const struct Scene* s, int i, int k); // never builds
void crowd_stats(const struct Scene* s, int i, CrowdStats* out);
// The scene at s->frame_current: every crowd brought to it (the sim type's evaluate).
void crowd_evaluate(struct Scene* s);
// Simulates every crowd up to `frame` (a jump); returns the frames simulated.
int crowd_catch_up(struct Scene* s, int frame);
void crowd_reset(struct Scene* s, int i); // forgets crowd i's frames (-1: all)
bool crowd_bake(struct Scene* s, int i, int task_id, char* err, int cap);
void crowd_free_bake(struct Scene* s, int i);
void crowd_scene_freed(struct Scene* s);
// What the crowds show now (the Rendered viewport restarts when it changes); 0 without crowds.
uint64_t crowd_display_key(const struct Scene* s);
void crowd_sim_register(void); // sim_registry.c
// Sets the crowds' runtime aside for a new scene / file (the next evaluation starts over).
void crowd_runtime_reset(const struct Scene* s);
// The colors of agent `agent` of crowd i (CROWD_MAX_TINTS packed RGB 10-10-10 over 0..2, linear; the type's cache's
// tint_* order). NULL when none.
const uint32_t* crowd_agent_tints(const struct Scene* s, int i, int agent);
// The color of one of an agent's tints (the float version of the packed one): the Material variation node of its
// material, then the type's value and hue variation.
void crowd_tint_of(const CrowdTypeDesc* ty, const CrowdTypeCache* c, int tint, uint32_t seed, float out[3]);
// What "//" stands for in the disk cache's folder (the .tlend's folder; the app sets it, tests too).
void crowd_set_base_dir(const char* dir);
// The disk cache's folder of crowd i as a path (resolved "//"), false when the crowd has none.
bool crowd_cache_path(const struct Scene* s, int i, char* out, int cap);
// The baked crowd i read from its files (crowd_cache.c): true when its frames come from the disk.
bool crowd_from_disk(const struct Scene* s, int i);

// --- Navmesh and flow fields (crowd_nav.c) ----------------------------------------------------------------------------
typedef struct CrowdNavStats {
    bool built;
    int nx, ny, walkable, blocked, goals;
    float cell;
    double build_ms;
} CrowdNavStats;
void crowd_nav_stats(const struct Scene* s, int i, CrowdNavStats* out);
// Where an agent at p would walk next toward goal g of crowd i (unit, ground plane; zero: there, or no way).
vec3 crowd_nav_direction(const struct Scene* s, int i, int goal, vec3 p);
// The walking cost from p to goal g (m, weighed by the regions and the walls' nearness); 1e30 when it can't get there.
float crowd_nav_distance(const struct Scene* s, int i, int goal, vec3 p);
bool crowd_nav_walkable(const struct Scene* s, int i, vec3 p);
// The navmesh and flow drawn in the viewport: triangles and lines (the renderer's LineVertex: xyz, rgba). Valid until
// the next call; counts 0 when nothing to show.
typedef struct CrowdDebugVert {
    float pos[3];
    float col[4];
} CrowdDebugVert;
void crowd_nav_debug(const struct Scene* s, const CrowdDebugVert** tris, int* ntris, const CrowdDebugVert** lines, int* nlines);

// --- Export (crowd_export.c) ------------------------------------------------------------------------------------------
typedef struct CrowdExportOptions {
    int crowd;                // -1: every crowd
    int frame_start, frame_end; // both 0: each crowd's range
    bool meshes;              // the agents' meshes (one per agent type and part, every agent in it, every frame)
    bool points;              // the agents as points (Alembic) / a PointInstancer of the types (USD)
    bool y_up;                // Alembic: Y up like Blender's; USD: Z up unless set
    float scale;
} CrowdExportOptions;
void crowd_export_defaults(CrowdExportOptions* o, bool alembic);
// Writes the crowds to an Alembic (.abc) or USD (.usd/.usda/.usdc) file, by the extension. Counts what it wrote
// (meshes, points, frames) when not NULL.
bool crowd_export(struct Scene* s, const char* path, const CrowdExportOptions* opt, int* meshes, int* frames, char* err, int cap);

// --- Path tracers (crowd_render.c) ----------------------------------------------------------------------------------
// The agents the render shows as mesh instances: each (agent, part) an instance of the part's object at the agent's
// matrix with its own deformed mesh (agents in the same pose share one). Appended to the particle instances
// (render.c); crowd_render_free frees the meshes after the build.
struct ParticleInstance;
int crowd_render_instances(struct Scene* s, bool render, struct ParticleInstance** inst, int* ninst);
void crowd_render_free(void);
int crowd_render_mesh_count(void); // the meshes the last call made (tests: the shared poses)

// --- Crowd anim graphs (crowd_anim.c) -------------------------------------------------------------------------------
// The parameters the crowd sets on every agent's graph (by name; others keep their default).
#define CROWD_PARAM_SPEED "speed"     // m/s along the ground
#define CROWD_PARAM_MOVING "moving"   // bool: speed above 0.1 m/s
#define CROWD_PARAM_TURN "turn"       // rad/s (left positive)
#define CROWD_PARAM_RANDOM "random"   // 0..1, fixed per agent
// A crowd anim graph for a character with the actions it finds by name (idle / walk / run, in pt / en / es): a state
// machine Idle <-> Locomotion (a 1D blend space by speed of walk and run at their root speeds), transitions by speed.
// Returns the graph index, -1. name NULL: "Crowd <object>".
int crowd_graph_template(struct Scene* s, int object, const char* name);
// The action whose name says it's an idle / walk / run clip of that object, -1 (kind 0 idle, 1 walk, 2 run).
int crowd_find_action(const struct Scene* s, int object, int kind);
// The root speed of an action on a character (m/s, its root bone's mean horizontal speed; 0 in place).
float crowd_action_root_speed(const struct Scene* s, int object, int action, int forward, int up);

// Per-agent state of a crowd anim graph (crowd_anim.c).
#define CROWD_AG_SM 2
#define CROWD_AG_CLOCKS 16
typedef struct CrowdAnimState {
    int8_t state[CROWD_AG_SM], from[CROWD_AG_SM];
    int16_t trans[CROWD_AG_SM];
    float state_time[CROWD_AG_SM], trans_time[CROWD_AG_SM];
    float clock[CROWD_AG_CLOCKS];   // per clip / blend space / random node: frame or phase
    int8_t cur[CROWD_AG_CLOCKS];    // random clips: the current sample
    float choice[CROWD_AG_CLOCKS];  // blend by bool: the weight of the true pose
    uint32_t seen;                  // update counter (fresh nodes)
    uint32_t seen_node[CROWD_AG_CLOCKS];
    float offset;                   // action frames every clip starts later (the type's random time offset)
    float random;                   // 0..1, fixed per agent (random clips, the "random" parameter)
    double time;                    // seconds of its graph (Time, Oscillator)
    bool init;
} CrowdAnimState;

typedef struct CrowdGraphPlan CrowdGraphPlan; // a graph made ready for many agents (clock slots, parameters)
CrowdGraphPlan* crowd_graph_plan(const struct Scene* s, int graph, const CrowdTypeCache* cache);
void crowd_graph_plan_free(CrowdGraphPlan* p);
// The actions the graph plays (clips, blend space and random samples), unique. Returns how many (<= cap).
int crowd_graph_actions(const struct Scene* s, int graph, int* out, int cap);
// One step of an agent's graph: params (by the plan's slots) -> pose and the root motion of the step (agent space).
typedef struct CrowdAnimIn {
    float speed, turn, random;
    float dt;              // seconds
    float rate;            // the playback's rate (fitting the speed)
} CrowdAnimIn;
void crowd_anim_step(const CrowdGraphPlan* p, const struct Scene* s, const CrowdTypeCache* cache, CrowdAnimState* st,
                     const CrowdAnimIn* in, CrowdPose* out, vec3* root_delta);
// The natural speed of what the graph plays at a given speed parameter (the root speeds blended, or the blend space's
// X positions when the clips are in place): what the playback's rate divides.
float crowd_graph_natural_speed(const CrowdGraphPlan* p, const CrowdTypeCache* c, float speed);

// --- Demonstration (crowd_demo.c) ------------------------------------------------------------------------------------
// A character for crowds: a skinned mannequin with Idle, Walk and Run (root motion) actions, facing +X. Returns the
// armature object, -1.
int crowd_demo_character(struct Scene* s, const char* name, vec3 at, const float color[3]);
// The demo scene: rolling ground, walls, a repeller, a target and a path, two characters, a prop, and the crowd tree
// (two crowds). Returns the nodes added.
int crowd_demo_build(struct Scene* s);

// The templates of the editor (Templates menu).
typedef struct CrowdTemplate {
    const char* name; // msgid
    const char* hint; // msgid
    int flee;         // S28a: 0, or CROWD_FLEE_* + 1: the template also makes the danger (a fire, a wave) in the scene
} CrowdTemplate;
// S28a: the dangers of the two presets, made with the simulations that already exist (crowd_flee.c): a fire in a
// smoke domain of 4 m and a wave in a liquid domain of 10 x 6 m, around `at`. Return the domain's object (-1).
enum { CROWD_FLEE_FIRE = 0, CROWD_FLEE_WAVE = 1 };
int crowd_flee_add_fire(struct Scene* s, vec3 at);
int crowd_flee_add_wave(struct Scene* s, vec3 at);
// The whole preset at the 3D cursor: the active character as the agent (a demo character when there is none), the
// crowd's nodes with Flee danger, and the danger. False when it could not.
bool crowd_flee_preset(struct Scene* s, int kind);
int crowd_template_count(void);
const CrowdTemplate* crowd_template_at(int i);
// Makes the template's objects (when it needs them) and nodes; returns the nodes added (0: failed).
int crowd_template_apply(struct Scene* s, NodeTree* t, int index, vec3 at);
