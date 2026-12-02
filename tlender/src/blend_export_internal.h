// Shared state of the .blend exporter (blend_export.c: scene, objects, meshes, materials; blend_export_anim.c:
// armatures, constraints, custom properties, drivers, actions).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "blend_export.h"
#include "blend_write.h"

// Blender's ID codes
#define ID_SCE BLEND_CODE('S', 'C', 0, 0)
#define ID_OB BLEND_CODE('O', 'B', 0, 0)
#define ID_ME BLEND_CODE('M', 'E', 0, 0)
#define ID_MA BLEND_CODE('M', 'A', 0, 0)
#define ID_CA BLEND_CODE('C', 'A', 0, 0)
#define ID_LA BLEND_CODE('L', 'A', 0, 0)
#define ID_WO BLEND_CODE('W', 'O', 0, 0)
#define ID_IM BLEND_CODE('I', 'M', 0, 0)
#define ID_AR BLEND_CODE('A', 'R', 0, 0)
#define ID_AC BLEND_CODE('A', 'C', 0, 0)
#define ID_GR BLEND_CODE('G', 'R', 0, 0)
#define ID_CU BLEND_CODE('C', 'U', 0, 0)
#define ID_KE BLEND_CODE('K', 'E', 0, 0)
#define ID_LT BLEND_CODE('L', 'T', 0, 0)

// Object types (Object.type)
enum { BOB_EMPTY = 0, BOB_MESH = 1, BOB_CURVE = 2, BOB_LAMP = 10, BOB_CAMERA = 11, BOB_ARMATURE = 25 };

typedef struct ExpImage {
    char path[260];     // Tlender's (absolute or as typed)
    char name[64];      // the Image datablock's
    int colorspace;     // IMAGE_COLORSPACE_*
    int alpha_mode;     // IMAGE_ALPHA_*
    uint64_t addr;
} ExpImage;

typedef struct Exp {
    Scene* s;
    const BlendExportOptions* opt;
    BlendExportReport* rep;
    const BlendTarget* target;
    BlendFile tpl;
    BlendWriter w;
    char out_dir[1024];             // folder of the .blend (relative image paths)
    // Output addresses (0: not written)
    bool* export_ob;                // per Tlender object
    uint64_t* ob_addr;              // per object
    uint64_t* ob_data;              // per object: its camera / light data
    uint64_t* me_addr;              // per mesh slot
    uint64_t* ke_addr;              // per mesh slot: its shape keys (Key), 0
    uint64_t* ac_key_addr;          // per action slot: the action of its shape key curves (on the Key), 0
    uint64_t* baked_key_addr;       // per object: the same for its baked action
    bool* ke_anim;                  // per mesh slot: the Key's AnimData was written (by its first user)
    uint64_t* cu_addr;              // per curve slot
    uint64_t* ma_addr;              // per material
    uint64_t* ar_addr;              // per armature slot
    uint64_t* ac_addr;              // per action slot
    int* ac_owner;                  // per action: the object it was written for (slot names), -1
    uint64_t scene, view_layer, world, coll, wgt_coll;
    uint64_t* coll_addr;            // per collection of the scene (collection.h): its Collection ID (0 for the Scene Collection)
    int coll_count;
    uint64_t widget_ob[16];         // custom bone shapes: one widget object per BoneShape
    ExpImage* images;
    int image_count, image_cap;
    // Baked actions (bake_layers): per object, the action written for it instead of its layers
    Action* baked;          // per object (has_baked): not in the scene
    bool* has_baked;
    uint64_t* baked_addr;
    // Objects that are not Tlender's (the Spline IK curves): in the collection, hidden
    uint64_t* extra_ob;
    int extra_count, extra_cap;
    // Spline IK curve object of each (armature object, bone, constraint), in the order they were made
    struct ExpSpline { int object, bone, con; uint64_t curve_ob; }* splines;
    int spline_count, spline_cap;
    // Warnings (msgid lines, translated when the report is filled)
    int lost_sockets, lost_constraints, lost_spline_ik, lost_layers, lost_graphs, lost_drivers;
    int approx_layers; // animation layers written as NLA strips that don't say all the layer does
    int lost_clip_options; // NLA strips with a matched bone or a sound (nla.h, I13): not in the file
    int lost_deformers;    // studio deformers of the stack (plan item I21): Blender has no such modifiers
    // Rigid bodies (blend_export_rigid.c): the world's collections and the helper empty of each constraint (0: none)
    uint64_t rb_group, rb_constraints;
    // Geometry Nodes (M2e): the GeometryNodeTree written for each scene group (invalid: not yet), the modifiers left
    // without their group (a target whose template has no geometry nodes)
#define EXP_MAX_GEO_GROUPS 256
    BwRef geo_nt[EXP_MAX_GEO_GROUPS];
    int lost_geo_groups;
    uint64_t* rb_helper;
    // Animated properties (animprop.h): the materials whose node tree already got its AnimData (by its first user), and
    // the driver targets that read the scene (its address is known after write_scene)
    bool* ma_anim;
    BwRef* scene_targets;
    int scene_target_count, scene_target_cap;
    // Movie clips (blend_export_clip.c): the MovieClip written for each clip of the scene's tracking
#define EXP_MAX_CLIPS 64
    uint64_t clip_addr[EXP_MAX_CLIPS];
    int hair_systems, approx_hair; // blend_export_hair.c
    // Custom properties that point at a datablock (PROP_ID): their IDPropertyData gets the address once every ID is
    // written (exp_resolve_prop_ids)
    struct ExpIdFix* idfix;
    int idfix_count, idfix_cap;
    // Scenes and View Layers (scene_set.h, render_layers.h): the Scene block being written (its name; the collection
    // holding its objects in the combined scene of a file with several scenes, -1: the live scene's own; the top
    // collections of the other scenes, left out of the live one's master) and how many Worlds were written (their names
    // made unique)
    const char* scene_name;
    int scene_top;
    const bool* top_coll;
    int world_count;
} Exp;

void exp_resolve_prop_ids(Exp* e);
// The Scene's custom properties and its "cycles" group: the file's (*from_file) or the template's; returns that group.
BwRef exp_write_scene_props(Exp* e, BwRef sc, bool* from_file);

void exp_warn(Exp* e, const char* fmt, ...);
// A new DATA struct cloned from the first instance of that type in the template (its defaults), with the members in
// skip cleared ("Struct.member" or ".member"; next / prev of the struct itself are always cleared).
BwRef exp_proto(Exp* e, const char* type_name, const char* skip);
// An ID property group's member by name (props: the group IDProperty), or an invalid ref.
BwRef exp_idprop_find(BwRef group, const char* name);
uint64_t exp_double_props(Exp* e, const char* const* names, const double* vals, int n); // blend_export_anim.c

// blend_export_mods.c
// A new modifier struct (Blender's type id btype) with the ModifierData header filled from the Tlender toggles.
BwRef exp_modifier_new(Exp* e, const char* struct_name, int btype, const char* name, uint32_t flags, int uid);
// A modifier of Tlender's stack appended to the object's list (false: a type Blender's file doesn't get from here).
struct Modifier;
bool exp_write_modifier(Exp* e, BwRef ob, const struct Modifier* m, int uid);
// blend_export.c: the address of the GeometryNodeTree written for the scene's group `name` (written on first use, one
// user more each call), 0 when there is none or the target's template has no geometry nodes.
uint64_t exp_geo_group(Exp* e, const char* name);

// blend_export_anim.c
// Armature data (bones, B-Bones, collections) of an armature slot; pose, constraints and custom shapes of its object.
uint64_t exp_write_armature(Exp* e, int arm_index, int object);
void exp_write_pose(Exp* e, BwRef ob, int object);
void exp_write_object_constraints(Exp* e, BwRef ob, int object);
// Rigid bodies (blend_export_rigid.c): the body / constraint of an object (in write_object), the helper empties (after
// the objects), the world's collections (before the scene) and the world (in write_scene).
void exp_write_rigid_object(Exp* e, BwRef ob, int index);
void exp_write_rigid_helpers(Exp* e);
void exp_write_rigid_collections(Exp* e);
void exp_write_rigid_world(Exp* e, BwRef sc);
// blend_export_seq.c: the sequencer (Editing, sound strips, bSound, channels) and the scene audio
void exp_write_sequencer(Exp* e, BwRef sc);
// Lighting (blend_export_light.c): a Lamp's settings, then (after the scene) light groups and light / shadow linking
void exp_light_settings(Exp* e, BwRef la, const struct Object* o);
void exp_write_lighting(Exp* e);
bool exp_coll_excluded(const Exp* e, int coll); // some emitter uses the collection with Exclude
// Hair (blend_export_hair.c): the strands hairs are not objects in the file (mark before writing; their surfaces are
// exported with them) but particle systems of their surface mesh (in write_object); the report's line.
void exp_hair_mark_objects(Exp* e);
void exp_write_hair_systems(Exp* e, BwRef ob, int index);
void exp_hair_report(Exp* e);
// Custom properties of an object (and its bones, in exp_write_pose) as ID properties.
void exp_write_object_props(Exp* e, BwRef ob, int object);
// The custom properties of a datablock or struct of an owner (rig.h's TL_PROP_*), into its properties member (and
// Blender 5's system_properties)
void exp_write_owner_props(Exp* e, BwRef owner, const char* member, int object, const char* bone);
// bake_layers: objects with animation layers or an AnimGraph get a temporary action with their channels sampled on
// every frame, kept outside the scene (its values are restored afterwards); exp_finish_bake frees them.
void exp_bake(Exp* e);
void exp_finish_bake(Exp* e);
// Actions: every action used by an exported object (and the Action constraints), written once each.
void exp_write_actions(Exp* e);
// AnimData of an object: its action and drivers; with them the AnimData of its data (Camera, Light) and of the node trees
// of its materials for the curves and drivers of their properties (animprop.h).
void exp_write_animdata(Exp* e, BwRef ob, int object);
// The scene's own curves and drivers (render settings; the World's nodes go to the World's tree), in write_scene.
void exp_write_scene_animdata(Exp* e, BwRef sc);
// blend_export.c: the position of input `sock` of a node type in Blender's node (inputs[k] of a path), -1 when the
// template's node has no such input.
int exp_node_input_index(Exp* e, int type, int sock);
// Shape key paths (key_blocks["name"].value, eval_time) live on the mesh's Key in Blender, not on the object.
bool exp_is_key_path(const char* bone, int channel, const char* prop);
// Blender's Spline IK follows a curve object: one Bezier curve per Spline IK constraint, parented to its armature, a
// point at each control bone (handles along its Y axis) moved by a Hook modifier on that bone.
void exp_write_spline_curves(Exp* e);
// Custom bone shapes: widget meshes and objects (in their own excluded collection).
void exp_write_widgets(Exp* e);
bool exp_uses_widgets(const Exp* e);
// Movies, image sequences and reference images (blend_export_refimage.c)
uint64_t exp_write_image(Exp* e, const char* path, int colorspace, int alpha_mode); // blend_export.c's image writer
void exp_image_source(Exp* e, BwRef im, const char* path);    // Image.source of a movie / sequence
void exp_node_image_user(Exp* e, BwRef node, const char* path); // NodeTexImage.iuser
void exp_empty_refs(Exp* e, const struct Object* o, BwRef ob);    // an image empty
void exp_camera_refs(Exp* e, const struct Object* o, BwRef ca);   // Camera.bg_images
// Movie clips and the Camera Solver (blend_export_clip.c): every clip of the scene's tracking (before the objects), the
// address of one by name (or the active one), a Camera Solver made of a cloned bConstraint.
void exp_write_clips(Exp* e);
uint64_t exp_clip_addr(Exp* e, const char* name, bool active);
BwRef exp_camera_solver(Exp* e, BwRef bc, const struct BoneConstraint* c);
