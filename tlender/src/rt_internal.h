// Real-time engine: what rt_engine.c, rt_scene.c and rt_sync.c share.
#pragma once
#include "rt_engine.h"
#include "fire_light.h"

#define RTMAT_SIZE 12 // per material: albedo (3), emission (3), transparency (3), pad (as rt_shade.comp)
#define RT_HAIR_TRIS 2000000 // ribbon triangles per hair at most (RTO_HAIR: the viewport's first strands, wider)
#define RT_LOD_INFO 12    // per cluster: own sphere (4), own error, parent sphere (4), parent error, level, order (rt_cull.comp)
#define RT_LOD_ORDER 11   // the record k's last float: the k-th cluster in triangle order, as uint bits (rt_scene.c)
#define RT_LOD_MIN_TRIS 4096 // objects with fewer triangles keep one level

// What an object of the engine's scene is (rt_sync.c). The engine keeps the kernel's object index of every object it
// converted (its triangles' object), and finds it again in the scene by its name: moves, deformations, lights, hiding
// and adding update the scene in place, without converting it again.
#define RTO_OTHER 0  // nothing of its own to render (camera, empty, armature)
#define RTO_STATIC 1 // its triangles are in the static level (hair, volumes, grass): a change converts the scene again
#define RTO_MESH 2   // a mesh or curve with a bottom level of its own: a move is its instance's transform
#define RTO_LIGHT 3  // a lamp: its record is written again when it changes
#define RTO_HAIR 4   // a hair's strands: a level of its own whose ribbons the GPU makes again when the surface, the guides or the
                     // camera change (hair_gpu.h: hair_rt_record; rt_dynamic.c refits the level)

typedef struct RtObj {
    char name[64];
    int type;            // ObjectType when converted
    int kind;            // RTO_*
    int scene;           // its index in the scene at the last sync, -1: gone
    bool hidden;         // not rendered now (hidden, out of the render, deleted): its instance and clusters off
    bool present;        // in the scene at the last sync
    uint32_t first, count;       // its triangles (RTO_MESH), count 0: none yet
    uint32_t cl_first, cl_count; // its clusters
    int block;           // its bottom level (RTO_MESH with triangles), -1
    float build[12];     // world rows when its triangles were made
    float cur[12];       // now
    float gen0[12];      // its texture space (generated coordinates) when its triangles were made
    uint64_t look;       // what converting would make of it besides its pose: mesh slot, materials, color, type
    uint64_t look_rest;  // the same without the mesh slot: a deleted object's room taken again (rt_dynamic.c, revive)
    // deformation: the triangles made again from the mesh's corners (rt_engine.c, rt_dyn.comp)
    uint32_t* corners;   // 3 loop indices per triangle, NULL: none yet
    uint32_t ncorners;   // loop count of the mesh it indexes
    uint64_t topo;       // the topology the table is for (rt_mesh_topology of the mesh it renders)
    uint64_t base_topo;  // the topology of its mesh before the modifiers (the GPU skinning's)
    uint64_t dkey;       // revision / deformation of its mesh the triangles were made from
    bool emissive;       // has triangle lights
    // the cluster LOD hierarchy (rt_lod.c): objects of RT_LOD_MIN_TRIS triangles or more
    uint32_t* perm;      // its triangles were reordered into compact clusters: new -> converted order (the corner tables)
    uint32_t lod_first, lod_count; // its coarse triangles (after the converted ones)
    uint32_t* lod_src;   // 3 per coarse triangle: the corner (triangle * 3 + slot of its own) each corner copies
    uint32_t* lod_cl;    // while converting: its clusters (8 per: leaves, then the levels), lod_info alongside
    float* lod_info;
    uint32_t lod_ncl;
    int lod_levels;      // 1: leaves only
    int lamp;            // RTO_LIGHT: its lamp slot, -1
    uint64_t lamp_cfg;   // RTO_LIGHT: what its record needs besides values (gobo, IES, linking): a change converts
    // RTO_HAIR: the strands converted (each 2 corners per point), the width factor that covers for the strands the triangle
    // budget leaves out, what its ribbons were last made from
    uint32_t hair_strands;
    float hair_widen;
    uint64_t hair_key;
} RtObj;

// A scene on the CPU, ready to upload. The kfloats are the renderer's with room to grow: the lamps, the objects and the
// materials are moved to the end with free slots (added lights, objects and their default materials), the triangles
// keep free slots before the spheres (tri_cap: the kernel's KD_NUM_TRIS).
typedef struct RtCpuScene {
    RenderScene rs;
    float* kf;          // kfloats with the moved tables (nkf floats)
    size_t nkf;
    float* verts;       // tri_cap + nsph triangles (9 floats; spheres: center and radius)
    float* attr;        // RENDER_TRI_ATTR per triangle
    uint32_t ntris, tri_cap, nsph;
    uint32_t* clusters; // 8 per cluster: bounds (6 floats), first triangle, count (rt_cull.comp)
    uint32_t nclusters, cluster_cap;
    float* lodinfo;     // RT_LOD_INFO per cluster (cluster_cap): a cluster without levels is always drawn
    uint32_t lod_first, nlod; // the coarse triangles of the LOD hierarchy: [lod_first, lod_first + nlod)
    double lod_ms;      // building the hierarchy
    uint32_t* sruns;    // the static level: runs of triangles (first, count) of no RTO_MESH object
    int nsruns;
    float* rtmat;       // RTMAT_SIZE per material (mat_cap)
    int nmat, mat_cap;  // materials converted, slots
    int nmat_used;      // slots used (default materials of objects added)
    int nobj, obj_cap;  // objects converted, slots
    int nlamps, lamp_cap, nlights; // lamps converted, lamp slots, every light (the lamp slots, triangles, World)
    int lamp_end;       // one past the last lamp slot in use (rt_lights_update)
    int light_off, cdf_off, obj_off, mat_off;
    float* lw;          // raw CDF weight of every light (the lamps' written again by rt_lights_update)
    int* lt_obj;        // object of every triangle light, -1
    float scene_r2;     // squared radius of the scene (a sun's power)
    int kd_flags;
    uint32_t node_groups; // of the materials' programs (RenderScene.node_groups)
    bool attrs;         // the materials read mesh attributes per triangle: new triangles can't be added
    bool vt_on;         // virtual textures (RtSettings.vt) and their pool
    int vt_pool_mb;
    RtObj* obj;         // obj_cap
    double build_ms;    // render_scene_build
    double mat_ms;      // the material averages
    uint32_t lod_min_tris; // the levels of detail's threshold (begin reads it from the scene; middle uses it)
    // S11 (fire_light.h): the lights made from the emission of the Volume objects that ask for them; rt_lights_update
    // keeps them in free lamp slots
    FireLight fire[FIRE_LIGHT_SCENE_MAX];
    int nfire;
    double fire_ms;        // making them (the kernel's volume shader over a lattice of each volume's box)
} RtCpuScene;

bool rt_cpu_scene_build(const Scene* s, const RenderCamera* cam, RtCpuScene* out, char* err, size_t err_cap);
// Its three parts (rt_scene.c): begin and end read the scene (main thread); middle does not (any thread).
bool rt_cpu_scene_begin(const Scene* s, const RenderCamera* cam, RtCpuScene* out, char* err, size_t err_cap);
bool rt_cpu_scene_middle(RtCpuScene* out);
void rt_cpu_scene_end(const Scene* s, RtCpuScene* out);
void rt_cpu_scene_free(RtCpuScene* c);
// The clusters of triangles [first, first + count) appended at cl + *n (cap clusters at most); returns how many.
uint32_t rt_make_clusters(const float* verts, uint32_t first, uint32_t count, uint32_t* cl, uint32_t* n, uint32_t cap);
// The LOD hierarchy of the big mesh objects (rt_lod.c), after their objects and before their clusters: reorders their
// triangles, appends the coarse ones, fills their RtObj lod_* fields. min_tris: objects from this size.
bool rt_lod_build(RtCpuScene* c, uint32_t min_tris);
void rt_lod_permute_corners(uint32_t* corners, const uint32_t* perm, uint32_t n); // a corner table made in the converted order
void rt_lod_default_info(float* info); // a cluster without levels

// --- rt_sync.c (CPU, no Vulkan) ---

// What converting would see in the scene besides the objects the engine updates in place: render settings, the
// World, materials, particles, hair, volumes, grass, instances, and the objects of the static level.
uint64_t rt_structure_hash(const Scene* s, const int* kind);
// Set by rt_view_sync / rt_view_set_scene for a plain view (RtView.plain), on this thread: the conversion and the
// structure hash read the scene as if its virtual textures and cluster LOD were off
extern _Thread_local int rt_conv_plain;
void rt_object_kinds(const Scene* s, int* kind); // RTO_* of every object (object_count)
uint64_t rt_object_look(const Scene* s, int i);
uint64_t rt_object_look_rest(const Scene* s, int i); // the look without the mesh slot (RtObj.look_rest)
uint64_t rt_mesh_topology(const Mesh* m);
uint64_t rt_mesh_dkey(const Scene* s, const Object* o);
uint64_t rt_lamp_config(const Object* o);
void rt_rows_of(const Object* o, float rows[12]);
// The loop index of each corner of the triangles converting makes of object i's mesh m (degenerate triangles left out,
// the object's matrix now): false when they are not `count`.
bool rt_tri_corners(const Scene* s, int i, const Mesh* m, uint32_t count, uint32_t* out);
// Object i's triangles as converting makes them (render.c's emit_mesh, without particles or attributes) at kernel object
// `kobj`, into verts / attr / corners (room for `cap`); materials of the scene by index, a mesh without one gets
// `default_mat`. Returns the triangles, -1: something converting would do differently (an emissive material).
int rt_emit_object(const Scene* s, int i, int kobj, const float* kf, int mat_off, int nmat_scene, int default_mat, float* verts,
                   float* attr, uint32_t* corners, uint32_t cap);
// The kernel's object record of scene object i (texture space, transforms, color, random number of kernel index k).
void rt_object_record(const Scene* s, int i, int k, float* rec);
// The lamp records of the scene's lights, by name into the lamp slots (new lights take free slots): written into
// kf's light table and c->lw; false when it can't be done in place (a new light without a free slot, a gobo or IES
// that wasn't converted, light linking that changed). changed: some record differs.
bool rt_lights_update(const Scene* s, RtCpuScene* c, float* kd, bool* changed);
// The CDF of the lights from c->lw (hidden objects' triangle lights: zero) into kf.
void rt_lights_cdf(RtCpuScene* c, const bool* obj_hidden);
