// Pipeline: data linked between .tlend files by department (Blender's Link / Append + Library Overrides), without UI.
//
// A file links another (File > Link): the library's objects come in with their meshes, materials, armatures and
// actions, tagged as its own (PipeItem: the local name and the name in the library). The file's department (the
// role of this file: modeling, texturing, rigging, animation, FX, lighting, render) decides which categories of a
// linked object it may override (PipeCat: transform, pose, animation, the rigger's properties, materials, UVs,
// weights...). Saving computes what differs from the library (hashes taken when it was linked) and writes:
// - the linked meshes without local overrides as empty stubs (the animation file keeps only what is its own);
// - the overridden data as it is (poses, actions, UVs, weights, materials), with the block "pipeline".
// Opening the file (scene_load_file -> pipeline_resolve_loaded) and Reload load the library again (recursively: a
// lighting file links the animation file, which links the rig, which links the model) and rebuild its objects,
// keeping the overrides: transform and pose by bone name, actions and materials by name, and the mesh data of the
// department (UVs, weights, shape keys, face materials) moved onto the library's new mesh: exactly when the topology
// is the same, by nearest surface point otherwise (Blender's Data Transfer); a large change is a conflict to review.
// A library linked as a layer (an animation file plus a texturing layer on top: the final layers of lighting and
// render) adds what its role provides onto the objects that already exist instead of new copies.
// The files are watched (pipeline_check_files): a library saved again goes out of date (or reloads by itself).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct Scene;
struct Mesh;

#define TL_PIPE_PATH_LEN 520
#define TL_PIPE_NAME_LEN 64
#define TL_PIPE_MAX_LIBS 64
#define TL_PIPE_MAX_DEPS 16
#define TL_PIPE_NS_LEN 32

// Departments, in the order of the pipeline (Modeling > Texturing / Rigging > Animation > FX > Lighting > Render). The
// role of a link is what its file is; the department of a file what it may override.
typedef enum PipeRole {
    PIPE_ROLE_GENERAL = 0, // no department: everything may be overridden
    PIPE_ROLE_MODEL,
    PIPE_ROLE_TEXTURE,
    PIPE_ROLE_RIG,
    PIPE_ROLE_ANIM,
    PIPE_ROLE_FX,
    PIPE_ROLE_LIGHTING,
    PIPE_ROLE_RENDER,
    PIPE_ROLE_COUNT
} PipeRole;

// What a file may override on a linked object.
typedef enum PipeCat {
    PIPE_CAT_TRANSFORM = 0, // location, rotation, scale
    PIPE_CAT_VISIBILITY,    // hidden, disabled in renders
    PIPE_CAT_RELATIONS,     // parent (object or bone)
    PIPE_CAT_POSE,          // the armature's pose (bone channels, by name)
    PIPE_CAT_ANIM,          // the actions of the layers, the AnimGraph; the library's actions' keys
    PIPE_CAT_PROPS,         // the values of the rigger's custom properties and of the shape keys
    PIPE_CAT_MATERIALS,     // material slots, face materials, the library's materials' nodes
    PIPE_CAT_UV,            // UV map and seams
    PIPE_CAT_WEIGHTS,       // vertex groups
    PIPE_CAT_SHAPEKEYS,     // shape keys (their shapes)
    PIPE_CAT_GEOMETRY,      // vertices and faces
    PIPE_CAT_MODIFIERS,     // the modifier stack (the Armature modifier too)
    PIPE_CAT_PHYSICS,       // rigid body, collision, force field, smoke
    PIPE_CAT_LIGHT,         // the light's settings
    PIPE_CAT_CAMERA,        // the camera's settings
    PIPE_CAT_COUNT
} PipeCat;
#define PIPE_BIT(c) (1u << (c))
#define PIPE_ALL ((1u << PIPE_CAT_COUNT) - 1u)
#define PIPE_MESH_CATS (PIPE_BIT(PIPE_CAT_UV) | PIPE_BIT(PIPE_CAT_WEIGHTS) | PIPE_BIT(PIPE_CAT_SHAPEKEYS) | PIPE_BIT(PIPE_CAT_GEOMETRY))

typedef enum PipeStatus {
    PIPE_STATUS_OK = 0,   // up to date
    PIPE_STATUS_OUTDATED, // the file (or a library of it) was saved again
    PIPE_STATUS_CONFLICT, // reloaded, but a mesh changed a lot (or an object left the library): review
    PIPE_STATUS_MISSING,  // the file isn't there (the objects stay as they were)
    PIPE_STATUS_ERROR,    // it couldn't be read (message)
    PIPE_STATUS_COUNT
} PipeStatus;

typedef struct PipeDep { // a file the library read (itself and its own libraries), to watch
    char path[TL_PIPE_PATH_LEN];
    int64_t mtime;
    uint64_t size;
} PipeDep;

typedef struct PipeLib {
    char path[TL_PIPE_PATH_LEN];     // as written: "//folder/x.tlend" (relative to this file) or absolute
    char abs_path[TL_PIPE_PATH_LEN]; // where it was last read (used when the relative path doesn't resolve)
    int role;                        // PipeRole of the linked file
    bool layer;                      // adds its role's categories onto existing objects (pipe_role_provides)
    bool proxy;                      // light proxy: reduced meshes, simple materials (animation)
    float proxy_ratio;               // fraction of the vertices the proxy keeps (0.25)
    bool relative;                   // path written relative to this file
    // I46: the namespace of this reference (Maya's): its objects, materials and actions are named "ns:name", so the
    // same file may be referenced more than once (two of the same character). "": none (the names as in the file).
    char ns[TL_PIPE_NS_LEN];
    int version;                     // reloads since it was linked
    int status;                      // PipeStatus
    char message[256];               // why (translated when shown)
    int objects;                     // its objects in the scene
    float change;                    // last reload: largest relative change of a mesh (0: same)
    PipeDep deps[TL_PIPE_MAX_DEPS];
    int dep_count;
    double checked;                  // runtime: when the files were last looked at
} PipeLib;

typedef enum PipeItemKind { PIPE_ITEM_OBJECT = 0, PIPE_ITEM_MATERIAL, PIPE_ITEM_ACTION, PIPE_ITEM_COLLECTION } PipeItemKind;
typedef enum PipeItemFlag {
    PIPE_ITEM_MISSING = 1, // no longer in the library (kept as it was)
    PIPE_ITEM_CHANGED = 2, // its mesh changed a lot at the last reload (review the transferred data)
} PipeItemFlag;

typedef struct PipeItem {
    uint8_t kind;   // PipeItemKind
    uint8_t flags;  // PipeItemFlag
    int lib;        // index in PipelineData.libs
    char name[TL_PIPE_NAME_LEN];     // in this scene
    char lib_name[TL_PIPE_NAME_LEN]; // in the library
    uint32_t ov;    // overridden categories (objects) / content changed (bit 0: materials, actions); saved
    uint32_t revert; // runtime: categories to give back to the library at the next reload
    // hashes of the library's state per category (materials, actions: base[0]); then two parts that make a mesh worth
    // saving: the shape key values (in PROPS) and the face materials (in MATERIALS)
    uint64_t base[PIPE_CAT_COUNT + 2];
} PipeItem;
#define PIPE_HASH_SKVALUES PIPE_CAT_COUNT
#define PIPE_HASH_FACEMAT (PIPE_CAT_COUNT + 1)

typedef struct PipelineData {
    int department;   // PipeRole of this file
    uint32_t allow;   // what it may override (pipe_role_allow by default)
    bool auto_reload; // libraries saved again reload by themselves
    PipeLib* libs;
    int lib_count, lib_cap;
    PipeItem* items;
    int item_count, item_cap;
    uint32_t revision; // bumped by every change (the UI follows it)
} PipelineData;

// --- Data ------------------------------------------------------------------------------------------------------------
PipelineData* scene_pipeline(struct Scene* s); // made on first use; NULL without memory
void pipeline_free(PipelineData* p);           // frees and the pointer's data (p itself too)
PipelineData* pipeline_copy(const PipelineData* p); // deep (undo); NULL for NULL or without memory
void pipeline_set_department(struct Scene* s, int role); // and its default permissions

const char* pipe_role_name(int role);     // msgid
const char* pipe_role_label(int role);    // msgid of the file's role in the list ("Modelo", "Rig"...)
const char* pipe_cat_name(int cat);       // msgid
const char* pipe_status_name(int status); // msgid
uint32_t pipe_role_allow(int department); // the categories a department overrides by default
uint32_t pipe_role_provides(int role);    // what a file of this role adds as a layer
int pipe_role_stage(int role);            // place in the pipeline (Modeling 0 ... Render 5; general -1)

uint32_t pipeline_allowed(const struct Scene* s); // the file's permissions (all without a pipeline)
int pipeline_object_item(const struct Scene* s, int object); // index in items, -1: a local object
int pipeline_object_lib(const struct Scene* s, int object);  // index in libs, -1
// The object may be changed in that category: local, or linked with the permission.
bool pipeline_can_edit(const struct Scene* s, int object, int cat);
// The categories of a linked object that differ from the library now (whatever the permissions).
uint32_t pipeline_object_changes(const struct Scene* s, int object);
// Hash of an object's category, as the library state is kept (tests, UI).
uint64_t pipeline_hash_category(const struct Scene* s, int object, int cat);

// --- Linking ---------------------------------------------------------------------------------------------------------
typedef struct PipeLinkOptions {
    int role;          // PipeRole of the linked file
    bool layer;        // a layer onto the objects already linked (texturing over animation)
    bool proxy;        // light proxy (reduced meshes, simple materials)
    float proxy_ratio; // 0.25
    bool relative;     // the path relative to this file (needs the file's path)
    char ns[TL_PIPE_NS_LEN]; // the reference's namespace (letters, digits and _; "": none). A file already linked
                             // can be linked again only under another namespace.
} PipeLinkOptions;
// The defaults for a link of that role from a file of that department (the animation department links rigs as
// light proxies).
void pipe_link_options_default(PipeLinkOptions* o, int department, int role);

// Where the scene lives (relative paths) and how the meshes the scene drops are released (the app frees their GPU
// buffers first; NULL: mesh_free).
typedef struct PipeEnv {
    const char* scene_path;
    void (*release_mesh)(void* user, struct Mesh* m);
    void* user;
} PipeEnv;

// Links a .tlend: returns the library's index, -1 with the reason in err (translated).
// A namespace that is free for `path` in this scene: "name", "name2", "name3"... (base "": the file's name).
void pipeline_free_namespace(const struct Scene* s, const char* scene_path, const char* path, const char* base, char* out, size_t cap);
int pipeline_link(struct Scene* s, const PipeEnv* env, const char* path, const PipeLinkOptions* opt, char* err, size_t err_cap);
// Appends a .tlend (local copies, nothing linked: Blender's Append). Returns how many objects, -1 on error.
int pipeline_append(struct Scene* s, const PipeEnv* env, const char* path, char* err, size_t err_cap);
// Reloads a library from its file keeping the overrides (and every layer after it). False with the reason.
bool pipeline_reload(struct Scene* s, const PipeEnv* env, int lib, char* err, size_t err_cap);
bool pipeline_reload_all(struct Scene* s, const PipeEnv* env, char* err, size_t err_cap);
// Points a library at another file (relocate) and reloads it.
bool pipeline_relocate(struct Scene* s, const PipeEnv* env, int lib, const char* path, char* err, size_t err_cap);
// Removes a library: its objects leave the scene, or stay as local data (make_local: Blender's Make Local).
void pipeline_unlink(struct Scene* s, const PipeEnv* env, int lib, bool make_local);
// Gives categories of a linked object back to the library (reloads it). False with the reason.
bool pipeline_revert(struct Scene* s, const PipeEnv* env, int object, uint32_t cats, char* err, size_t err_cap);
// Looks at the files: a library whose file (or any library of it) changed goes out of date; returns how many changed
// since the last look (a missing file: missing). Cheap (one stat per file).
int pipeline_check_files(struct Scene* s, const char* scene_path);

// --- Files (fileio.c) ------------------------------------------------------------------------------------------------
// The mesh slot is written as an empty stub: only linked objects without mesh overrides use it.
bool pipeline_mesh_stub(const struct Scene* s, int mesh_slot);
// The block "pipeline" (after the sequencer): the libraries (paths relative to `path` when chosen) and the items with
// their overrides and library hashes.
void pipeline_save_tlend(FILE* f, const struct Scene* s, const char* path);
bool pipeline_load_tlend(FILE* f, char** line, size_t* cap, struct Scene* s, const char* path);
// After a load: the libraries read and their objects rebuilt with the saved overrides. A library that fails keeps its
// objects as saved (status missing / error).
void pipeline_resolve_loaded(struct Scene* s, const char* path);

void pipeline_object_renamed(struct Scene* s, const char* old_name, const char* new_name);

// --- Meshes (pipeline_transfer.c) ------------------------------------------------------------------------------------
typedef struct PipeTransfer {
    bool exact;      // same topology: copied element by element
    float moved;     // fraction of dst's vertices farther than 1% of the size from src's surface (or moved, exact)
    float max_dist;  // largest distance, relative to the bounding box's diagonal
    float count_ratio; // dst vertices / src vertices
} PipeTransfer;
// The two meshes have the same vertices and faces (counts and face corners).
bool pipe_mesh_same_topology(const struct Mesh* a, const struct Mesh* b);
// How much b changed from a (positions; topology by nearest surface point).
void pipe_mesh_compare(const struct Mesh* a, const struct Mesh* b, PipeTransfer* out);
// A change is large: more than a quarter of the vertices moved, half the vertices added or removed, or a part moved by
// more than a tenth of the size.
bool pipe_change_is_large(const PipeTransfer* t);
// Moves src's data of the categories (UV, WEIGHTS, SHAPEKEYS, MATERIALS: face materials) onto dst: copied when the
// topology is the same, else by the nearest point of src's surface (per vertex, per face corner keeping each face on
// one island, per face). dst must be rebuilt (mesh_rebuild). False without memory.
bool pipe_transfer_mesh(struct Mesh* dst, const struct Mesh* src, uint32_t cats, PipeTransfer* rep);
// A light proxy of `in` (vertex clustering keeping about ratio of the vertices): the weights and shape keys follow,
// face materials kept, no UVs. out is a new mesh (rebuilt). False without memory.
bool pipe_proxy_mesh(struct Mesh* out, const struct Mesh* in, float ratio);

// --- Helpers (tests, UI) ---------------------------------------------------------------------------------------------
void pipe_abs_path(const char* scene_path, const char* stored, char* out, size_t cap); // "//" against the scene's folder
void pipe_rel_path(const char* scene_path, const char* abs, char* out, size_t cap);    // "//..\x.tlend", abs elsewhere
const char* pipe_lib_file_name(const PipeLib* L);
struct Material;
struct Action;
uint64_t pipe_material_hash(const struct Material* m); // the nodes (not their places nor selection)
uint64_t pipe_action_hash(const struct Action* a);     // the curves and keys (not the selection)
bool pipe_reading_library(void);                       // inside the read of a library (nested links)
