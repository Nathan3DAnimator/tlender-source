// Shared by the .blend importer's files: blend_import.c (file, objects, meshes, cameras, lights, world, merging into
// the scene, report), blend_import_nodes.c (materials and their node trees) and blend_import_anim.c (armatures,
// constraints, custom properties, actions, drivers). Everything is read through the file's own SDNA (blend_read.h), by
// member names, with the renames of each Blender version listed as alternatives ("dscale|dsize").
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "blend_import.h"
#include "blend_read.h"

// --- Blender's enums (DNA_*_types.h) -------------------------------------------------------------------------------
enum { BOB_EMPTY = 0, BOB_MESH = 1, BOB_CURVES_LEGACY = 2, BOB_SURF = 3, BOB_FONT = 4, BOB_MBALL = 5, BOB_LAMP = 10,
       BOB_CAMERA = 11, BOB_SPEAKER = 12, BOB_LIGHTPROBE = 13, BOB_LATTICE = 22, BOB_ARMATURE = 25,
       BOB_GPENCIL_LEGACY = 26, BOB_CURVES = 27, BOB_POINTCLOUD = 28, BOB_VOLUME = 29, BOB_GREASE_PENCIL = 30 };
// Rotation modes (objects, pose channels)
enum { ROT_AXIS_ANGLE = -1, ROT_QUAT = 0, ROT_XYZ = 1, ROT_ZYX = 6 };
// Object.partype
enum { PAR_OBJECT = 0, PAR_SKEL = 4, PAR_VERT1 = 5, PAR_VERT3 = 6, PAR_BONE = 7 };
// BezTriple.ipo
enum { BIPO_CONST = 0, BIPO_LIN = 1, BIPO_BEZ = 2 };

// --- Import context ------------------------------------------------------------------------------------------------

// Pointer -> int map (the struct's address in the file buffer, unique per instance).
typedef struct PtrMap {
    const void** keys;
    int* vals;
    uint32_t cap; // power of two
    int count;
} PtrMap;

int ptrmap_get(const PtrMap* m, const void* key);  // -1 when missing
void ptrmap_set(PtrMap* m, const void* key, int val);
void ptrmap_free(PtrMap* m);

typedef struct ObInfo {
    BlendRef ob;
    int type;            // Blender object type
    int parent;          // index in Ctx.obs, -1
    bool in_scene;       // linked into the scene's collections (else only someone's parent)
    bool hidden, selected;
    int tl;              // its object in the import scene, -1 when not imported
    int rotmode;
    bool rot_baked;      // its rotation keys were resampled to Euler XYZ
} ObInfo;

typedef struct Ctx {
    BlendFile* f;
    Scene* s;            // the import scene: built from scratch, then merged into (or swapped for) the target
    BlendImport* imp;
    BlendImportOptions opt;
    char dir[1024];      // the .blend's folder, for paths relative to it ("//textures/a.png")
    const char* path;    // the .blend itself
    PtrMap img_map;      // Image -> index in img_paths
    char (*img_paths)[TL_IMAGE_PATH_LEN]; // the file of each Image read so far ("" when unusable)
    int img_count, img_cap;
    char img_dir[1024];  // where packed images are written (io_embedded_dir), made on first use
    int img_dir_state;   // 0 not tried, 1 made, 2 failed
    BlendRef scene, view_layer;
    float aspect;        // render aspect (camera field of view)
    ObInfo* obs;
    int ob_count, ob_cap;
    PtrMap ob_map;       // Object -> index in obs
    PtrMap mesh_map;     // Mesh -> mesh slot
    PtrMap mat_map;      // Material -> material index
    PtrMap data_props;   // object data whose custom properties were read (shared data: once)
    PtrMap arm_map;      // bArmature -> armature slot
    PtrMap curve_map;    // Curve -> curve slot
    PtrMap act_map;      // bAction (and slot) -> action slot
    int collections_visited;
    // Collections (collection.h): the scene's tree as walked (the master first) and the collections empties instance,
    // with the objects' links (index in obs, index here)
    BlendRef* colls;
    int* coll_parent;
    bool* coll_orphan;   // instanced but not in the scene's tree (excluded)
    int coll_count, coll_cap;
    PtrMap coll_map;     // Collection -> index in colls
    int (*coll_links)[2];
    int coll_link_count, coll_link_cap;
    int* coll_tl;        // index in colls -> the import scene's collection (build_collections; light linking reads it)
    // Blender 2.7x (no collections): the scene's 20 layers become "Collection N" (coll_layer: the layer, -1 for a real
    // collection); legacy_lay is the scene's visible layers (the others hidden)
    int* coll_layer;
    unsigned legacy_lay;
    unsigned legacy_exclude; // the layers the active render layer excludes (Exclude in Blender 2.80's view layer)
    bool legacy;         // a file before 2.80 (scene bases and layers, groups, lamps, Blender Internal)
    // Linked objects (sugestão #82): objects linked by themselves and library overrides whose data stays in the library,
    // read from their libraries at the end (blend_import.c, import_linked_objects)
    struct LinkObjReq* lobj;
    int lobj_count, lobj_cap;
    // Libraries opened for IDs linked by themselves (M6b: a material in a slot, an object's action): read in place,
    // with the context switched to the library (bi_lib_enter)
    struct BiLib* libs;
    int lib_count;
    // A8: the files of the folders a missing image is looked for in (find_by_name), listed once per import and folder
    // (a lookup per image and folder was most of opening a .blend kept on a network or cloud drive)
    PtrMap pf_map;             // A8: Image -> its packed file written ahead (bi_images_prefetch)
    char (*pf_path)[TL_IMAGE_PATH_LEN];
    uint8_t* pf_ok;
    char name_base[1024];      // the .blend's folder they were listed for ("" none yet)
    char** name_list[8];
    int name_count[8];
    bool name_listed[8];
    // The World's tree as read (its nodes' tl_node: the Tlender World's), for the paths of its animated inputs
    BlendNodeTree world_tree;
} Ctx;

// A library of linked IDs, opened once per stored path (state 1 open, 2 not found or unreadable).
typedef struct BiLib {
    char stored[1024];
    char dir[1024];
    BlendFile f;
    int state;
} BiLib;

typedef struct BiLibSave {
    BlendFile* f;
    char dir[1024];
} BiLibSave;

// The ID a placeholder at `addr` (in file f) stands for, read from its library (opened once; missing ones go to the
// report); code is the ID's block code. *lib gets the library's index for bi_lib_enter. NULL ref when not found.
BlendRef bi_linked_id(Ctx* c, const BlendFile* f, uint64_t addr, uint32_t code, int* lib);
// Reading data of a library: the context's file and folder become the library's until bi_lib_leave.
void bi_lib_enter(Ctx* c, int lib, BiLibSave* save);
void bi_lib_leave(Ctx* c, const BiLibSave* save);

// An object to read from a library: linked by itself (ob -1: added as it is) or the data of a library override (ob: the
// local object, an ObInfo index, then the scene's, that takes it), with the override's local pose of an armature.
typedef struct LinkObjReq {
    int ob;
    char lib[1024];             // the library's path as stored
    char name[64];              // the object's name in the library
    const void* deform_key;     // an override without an armature parent: the Object its Armature modifier deforms by
    int deform_ob;              // ...that object, as ob (-1: none)
    int nbones;
    char (*bone)[64];
    float (*pose)[10];          // loc x y z, quat w x y z, scale x y z
} LinkObjReq;

// --- Helpers (blend_import.c) ----------------------------------------------------------------------------------------
void* bi_calloc(size_t n, size_t size); // aborts without memory, like the rest of the program's small allocations
const char* bi_id_name(BlendRef id_owner, char* out, size_t cap); // "OBCube" -> "Cube"
int bi_list_count(BlendRef r, const char* member);
// Records a type name of something left out ("Bevel", "Shrinkwrap"...) for the report (once per name).
void bi_note_type(char* list, size_t cap, const char* name);
// One line of BlendImport.lost: what kind of thing ("driver", "constraint"...), its owner ("Object:Rig") and what/why.
void bi_lost(BlendImport* imp, const char* kind, const char* owner, const char* fmt, ...);
// Absolute path of a file path stored in the .blend ("//" = the .blend's folder).
void bi_abs_path(const Ctx* c, const char* stored, char* out, size_t cap);
// Lighting (blend_import_light.c): a Light's settings (temperature, exposure, Normalize, shadows, spread, portal), and
// after the collections the light groups and light / shadow linking of every object; the collections only linking uses
// are walked as excluded ones (bi_walk_collection_orphan, blend_import.c).
void bi_light_settings(Ctx* c, BlendRef la, struct Object* t);
// Movies and image sequences (blend_import_nodes.c): an Image's file, an ImageUser, and the Source and frames of an
// animated Image in the import scene's list (its index, -1 for a still)
const char* bi_image_file(Ctx* c, BlendRef ima);
extern double bi_prof_images, bi_prof_packed;
void bi_name_lists_free(Ctx* c); // find_by_name's folder lists
void bi_images_prefetch(Ctx* c);  // A8: the packed images of the node trees written on every core, before the objects
extern int bi_prof_counts[2]; // seconds in the images' files (TLENDER_BLEND_PROFILE)
void bi_image_user(BlendRef iu, ImageUser* out);
int bi_image_animation(Ctx* c, BlendRef ima, const char* path, BlendRef iuser);
// Reference images (blend_import_refimage.c): an image empty's image, a camera's background images
void bi_object_refs(Ctx* c, BlendRef ob, BlendRef data, struct Object* t);
void bi_lighting(Ctx* c);
void bi_walk_linking_collections(Ctx* c);
void bi_walk_collection_orphan(Ctx* c, BlendRef coll);
// Hair and particles (blend_import_hair.c): Curves objects (made hair objects, placeholders until then) and the meshes'
// legacy particle systems; after every object exists and has its parent.
void bi_hair_and_particles(Ctx* c);

// Rotations: Blender's Euler orders (1..6 = XYZ..ZYX), quaternions (w, x, y, z), axis-angle; r[col][row].
void bi_euler_to_mat3(const float e[3], int order, double r[3][3]);
void bi_quat_to_mat3(const float q[4], double r[3][3]);
void bi_axis_angle_to_mat3(const float axis[3], float angle, double r[3][3]);
void bi_mat3_to_quat(const double r[3][3], float q[4]);
void bi_mat3_to_euler_xyz(const double r[3][3], const float* prev, float out[3]); // closest to prev when given
// The rotation of a channel set in any mode, as a matrix.
void bi_rotation_mat3(int rotmode, const float eul[3], const float quat[4], const float axis[3], float angle,
                      double r[3][3]);

// IDProperties: a child of a group by name (null ref when missing).
BlendRef bi_idprop_child(BlendRef group, const char* name);
double bi_idprop_number(BlendRef p, double def);
void bi_import_scene_props(Ctx* c, BlendRef sce); // the Scene's custom properties (owner TL_OWNER_SCENE)
// A datablock's / struct's property groups (properties, Blender 5's system_properties) for an owner (rig.h)
void bi_import_props_of(Ctx* c, BlendRef props, BlendRef sys, int object, const char* bone);
void bi_import_texts(Ctx* c); // the file's Text datablocks (rig.h: TL_PROP_TEXT) // the number an IDProperty holds (int, float, double, bool)

// --- Meshes (blend_import.c) ---------------------------------------------------------------------------------------
// A "Smooth by Angle" modifier (Shade Auto Smooth of Blender 4.1+, a Geometry Nodes asset; m: the modifier list's
// element) on the mesh object t: its angle becomes the auto smooth of t's mesh. False for any other node group.
bool bi_smooth_by_angle(Ctx* c, BlendRef m, Object* t);

// --- Materials (blend_import_nodes.c) -----------------------------------------------------------------------------
// The material's Tlender index (converted on first use), -1 for a null ref.
int bi_material(Ctx* c, BlendRef ma);
// The Background color/strength of a world.
void bi_world(Ctx* c, BlendRef wo, RenderSettings* r);
// A 2.7x lamp's node tree: the Emission node's Strength and Color (false without one)
bool bi_light_emission(BlendRef nt, float* strength, float color[3]);
void bi_compositing(Ctx* c, BlendRef sce); // the scene's compositing tree into c->s->comp_tree
#define R_DOCOMP (1 << 6) // RenderData.scemode: Compositing on
#define R_DOSEQ (1 << 0)  // ... Post Processing > Sequencer on
void bi_free_tree(BlendNodeTree* t);
// Geometry Nodes (plan item M2e): a GeometryNodeTree into a group of the import scene (read once per name; its index, -1
// when nt is not one); a Geometry Nodes modifier (m: the modifier list's element, md its ModifierData) on the mesh object
// `object` with its group, false when its group can't be read.
int bi_geonodes_group(Ctx* c, BlendRef nt);
bool bi_geonodes_modifier(Ctx* c, BlendRef m, BlendRef md, int object);

// --- Rigging and animation (blend_import_anim.c) ------------------------------------------------------------------
// Armature data of an armature object (its slot in the import scene), -1 when it can't be read.
int bi_armature(Ctx* c, ObInfo* o, BlendRef arm);
// After every object exists: pose channels, constraints (bone and object), custom properties, Armature modifiers'
// objects, actions, drivers.
void bi_rig_and_animation(Ctx* c);
// Curve objects that only carry a Spline IK (a Bezier spline hooked to the control bones, no children): Tlender's Spline IK
// needs no curve, so they are not imported (skip[i] for Ctx.obs[i]).
void bi_spline_helpers(Ctx* c, bool* skip);
// The control bones of a Spline IK curve (see blend_import_anim.c); 0 when the curve is not hooked to bones.
int bi_spline_ik_hooks(Ctx* c, BlendRef cob, char names[][TL_BONE_NAME_LEN], int max, BlendRef* arm_ob, bool* ctrl_rot);

// --- Modifiers (blend_import_mods.c) ---------------------------------------------------------------------------------
// A Blender modifier of a type the stack has, appended to the object's stack (approx: something was left out); false
// for the other types. bi_modifier_type: Blender's eModifierType -> ModifierType (-1); btype the other way.
bool bi_import_modifier(Ctx* c, int object, BlendRef m, BlendRef md, int btype, bool* approx);
int bi_modifier_type(int btype);
// A Subdivision modifier's settings (m: the ModifierData).
struct SubsurfSettings;
void bi_subsurf_settings(Ctx* c, BlendRef m, struct SubsurfSettings* s);
int bi_modifier_btype(int type);

// --- Rigid bodies (blend_import_rigid.c) ---------------------------------------------------------------------------
// After every object exists: the Rigid Body World, the bodies of its collection and the constraint empties.
void bi_rigid(Ctx* c);
// The sequencer's sound strips and the scene audio (blend_import_seq.c), and what they need from the animation importer
void bi_sequencer(Ctx* c, BlendRef sce);
// Camera cuts made in Blender's sequencer: the Scene strips of `edit` that film `target` through a camera (the edit
// scene's, or the target's own strips of itself) become shots of the import scene (shots.h) over the target's frames
// they show. prepare: only brings their cameras in (before the objects are built; bi_add_ob); then, after, the shots.
void bi_scene_cuts(Ctx* c, BlendRef edit, BlendRef target, bool prepare);
// True when the scene has no objects of its own and its sequencer films another scene (an edit scene): *target is it.
bool bi_edit_scene_target(Ctx* c, BlendRef sce, BlendRef* target);
int bi_add_ob(Ctx* c, BlendRef ob, bool in_scene); // the scene's objects list (blend_import.c), its index
// Movie clips with their tracking and solved cameras (blend_import_clip.c) into the import scene's tracking, before the
// objects (the cameras' backgrounds and the Camera Solver name them); the index of an imported clip, -1.
void bi_movie_clips(Ctx* c);
int bi_clip_index(Ctx* c, BlendRef clip);
bool bi_read_fcurve(Ctx* c, BlendRef fc, FCurve* out);
int bi_action_fcurves(BlendRef act, BlendRef** out); // every curve of the action (malloc'd list)
int bi_rigid_mesh_source(int dna); // eRigidBody_MeshSource -> RigidMeshSource
int bi_rigid_con_type(int dna);    // RBC_TYPE_* -> RigidConstraintType

// Animated properties of an ID other than an object (animprop.h): the curves and drivers of its AnimData go to the
// owner (an object, or TL_OWNER_SCENE) under prefix: "data." (Camera, Light), "material_slots[k].material.node_tree."
// (a material's node tree), "" (the scene), "world.node_tree." (the World's tree). blend_import_anim.c.
void bi_id_animation(Ctx* c, int owner, BlendRef adt, const char* prefix);
