// Crowds: what the crowd_*.c files share (crowd.h is the public side).
#pragma once
#include "crowd.h"

struct Scene;

// --- Pose caches (crowd_anim.c) ---
// What a type's cache is made from: changes when the character, its meshes, the actions or the axes change.
uint64_t crowd_type_key(const struct Scene* s, const CrowdTypeDesc* ty, const int* actions, int nact);
// Builds the pose cache of a type for those actions (every frame of each, skinned on the CPU). False without object
// or memory (out is then empty).
bool crowd_type_build(const struct Scene* s, const CrowdTypeDesc* ty, const int* actions, int nact, CrowdTypeCache* out);
void crowd_type_free(CrowdTypeCache* c);
// The agent space of a type (its axes): world direction -> agent (rows: forward, left, up).
void crowd_axis_basis(int forward, int up, vec3* f, vec3* l, vec3* u);
float crowd_fps(const struct Scene* s);

// --- Anim graph plans (crowd_anim.c) ---
bool crowd_graph_plan_valid(const CrowdGraphPlan* p, const struct Scene* s, int graph, const CrowdTypeCache* cache);
// The agent's state set aside (its first update): random phases from `random` and the type's time offset.
void crowd_anim_init(const CrowdGraphPlan* p, CrowdAnimState* st, float random, float offset_frames);

// --- Random numbers (deterministic per agent) ---
static inline uint32_t crowd_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static inline float crowd_rand01(uint32_t seed, uint32_t salt) {
    return (float)(crowd_hash(seed * 0x9E3779B9u + salt * 0x85EBCA6Bu + 0x632BE5ABu) >> 8) / 16777216.0f;
}
// The agent's tint: [0] the value multiplier, [1] the hue turn (fraction of the circle), from its type's variation.
void crowd_agent_tint(const CrowdTypeDesc* ty, uint32_t seed, float out[2]);
// A color with a tint applied (the viewport's part colors, the render's Object Info color).
void crowd_tint_color(const float tint[2], const float base[3], float out[3]);
// A linear color (0..2 per channel) packed in 10-10-10 bits, and back.
uint32_t crowd_pack_color(const float c[3]);
void crowd_unpack_color(uint32_t p, float out[3]);
// The tints of a type's cache made from its parts' slots (crowd_type_build).
void crowd_type_tints(const struct Scene* s, CrowdTypeCache* c);

// --- Triangles and rays (crowd_bvh.c: the ground, the walls, the navmesh) ---
typedef struct CrowdBNode {
    float lo[3], hi[3];
    int first, count; // leaf: triangles [first, first + count); inner: count 0, children first and first + 1
} CrowdBNode;
typedef struct CrowdBvh {
    float* tri;   // 9 floats per triangle (world)
    int ntri, cap;
    int* order;
    CrowdBNode* nodes;
    int nnodes;
    float lo[3], hi[3];
} CrowdBvh;
void crowd_bvh_free(CrowdBvh* b);
void crowd_bvh_add_object(const struct Scene* s, int object, CrowdBvh* b); // the world triangles of its evaluated mesh
bool crowd_bvh_build(CrowdBvh* b);
// The nearest hit of a ray within tmax: its distance (tmax when none) and the triangle's normal.
float crowd_bvh_ray(const CrowdBvh* b, vec3 o, vec3 d, float tmax, vec3* nrm);

// --- ORCA (crowd_orca.c: RVO2's optimal reciprocal collision avoidance) ---
typedef struct CrowdOrcaNb {
    float px, py, vx, vy;  // the neighbor's place and velocity, relative to nothing (world plane)
    float radius;
    bool obstacle;         // static (a repeller): this agent takes the whole avoidance
    bool moving;           // a moving obstacle (an animated object): the whole avoidance too, but not a hard line (one
                           // faster than the agent can leave no velocity free: the least violation, away from it)
} CrowdOrcaNb;
// The velocity nearest `pref` (|v| <= vmax) out of every neighbor's velocity obstacle over `horizon` seconds (dt: the
// step, for the ones already touching). Returns the number of ORCA lines (0: free).
int crowd_orca_velocity(float px, float py, float vx, float vy, float radius, float vmax, float prefx, float prefy,
                        const CrowdOrcaNb* nb, int n, float horizon, float dt, float* outx, float* outy);

// --- Navmesh (crowd_nav.c) ---
typedef struct CrowdNav CrowdNav;
typedef struct CrowdNavInput {
    const CrowdDesc* d;
    const CrowdBvh* ground; // NULL / empty: flat at ground_z
    float ground_z;
    const CrowdBvh* walls;
    float lo[2], hi[2];     // the area to cover (before the padding)
    // repellers' footprints (when nav_repellers): circles and boxes on the ground plane
    int nrep;
    const float (*rep)[7];  // cx, cy, r (0: box), ax.x, ax.y, hx, hy
    vec3 goal_pos[CROWD_MAX_GOALS];
} CrowdNavInput;
CrowdNav* crowd_nav_build(const struct Scene* s, const CrowdNavInput* in);
void crowd_nav_free(CrowdNav* n);
// A goal that moved (an animated target): its field made again when its cells changed. True when it did.
bool crowd_nav_update_goal(CrowdNav* n, const struct Scene* s, int g, vec3 pos);
vec3 crowd_nav_dir(const CrowdNav* n, int g, vec3 p);       // unit (or zero), ground plane
float crowd_nav_dist(const CrowdNav* n, int g, vec3 p);     // 1e30: unreachable
bool crowd_nav_inside_goal(const CrowdNav* n, int g, vec3 p);
float crowd_nav_clearance(const CrowdNav* n, vec3 p, vec3* grad); // m to the nearest blocked cell, its gradient
bool crowd_nav_is_walkable(const CrowdNav* n, vec3 p);
void crowd_nav_get_stats(const CrowdNav* n, CrowdNavStats* out);
// S28a: an extra cost over the built one, per cell from a function of its center (0: none; the cost becomes the built
// one times 1 + extra), and every goal's field made again. extra NULL: back to the built cost. True when a cell's
// cost changed.
bool crowd_nav_set_extra_cost(CrowdNav* n, float (*extra)(void* user, float x, float y), void* user);
float crowd_nav_cost_at(const CrowdNav* n, vec3 p); // the cell's cost now (0: outside)
// The navmesh drawn (rebuilt when it changes): triangles and lines into the arrays (malloc'd, freed by the caller).
void crowd_nav_draw(const CrowdNav* n, bool flow, CrowdDebugVert** tris, int* ntris, CrowdDebugVert** lines, int* nlines);

// --- Impostors (crowd_impostor.c) ---
#define CROWD_IMP_YAWS 16
#define CROWD_IMP_FRAMES 8
typedef struct CrowdImpostor {
    int tile_w, tile_h;          // pixels of a tile
    int cols, rows;              // the atlas in tiles: one row per (clip, frame), CROWD_IMP_YAWS per row
    int w, h;                    // pixels
    uint32_t* px;                // RGBA8: x y the octahedral normal, z the color (index into slot_*), w coverage
    float half_w, height, base;  // the card in the agent's space (scale 1): half width, height, the bottom's z
    int clip_row[CROWD_MAX_CLIPS + 1]; // first row of each clip (index clip + 1; 0: the rest pose), CROWD_IMP_FRAMES each
    float slot_color[256][3];    // per color of the atlas: the (part, slot)'s base color (linear)
    uint8_t slot_tint[256];      // and the agent's tint it takes (255: the base with the type's tint)
    int nslots;
    double build_ms;
} CrowdImpostor;
// The type's impostor atlas, made on the first call (NULL without memory).
const CrowdImpostor* crowd_impostor(CrowdTypeCache* c);
void crowd_impostor_free(CrowdImpostor* imp);

// --- Disk cache (crowd_cache.c) ---
// Frames of a crowd in a folder: header.tlcc (key, range, agent count) and one file per frame (LZ4 of the records,
// their bytes shuffled by column).
bool crowd_cache_write_header(const char* dir, uint64_t key, int start, int end, int agents);
bool crowd_cache_read_header(const char* dir, uint64_t* key, int* start, int* end, int* agents);
bool crowd_cache_write_frame(const char* dir, int frame, const CrowdAgentFrame* f, int n);
CrowdAgentFrame* crowd_cache_read_frame(const char* dir, int frame, int n); // malloc'd, NULL when missing / bad
void crowd_cache_delete(const char* dir);
void crowd_cache_resolve(const char* name, const char* label, char* out, int cap); // "//", the crowd's folder in it
