// Animatable properties (Blender's RNA paths, without RNA): every value with a place in the interface can take keys and
// drivers. A property is addressed like an F-curve of an object's action: a CH_PROP curve whose `prop` is Blender's data
// path relative to the owner, with the array element as a trailing "[i]" (Blender keeps it apart, as array_index):
//
//   object                  hide_render, hide_viewport, display_type, color[0], is_shadow_catcher...
//   object data             data.lens, data.dof.focus_distance, data.energy, data.color[1], data.shape...
//   modifier                modifiers["Subdivision"].levels, modifiers["Mirror"].use_axis[1]...
//   material of a slot      material_slots[0].material.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value[0]
//   scene (TL_OWNER_SCENE)  render.film_transparent, cycles.samples, view_settings.exposure,
//                           world.node_tree.nodes["Background"].inputs["Strength"].default_value
//
// The paths are Blender's as seen from the object (or from the scene for the scene's owner), so the .blend export only
// splits them by the ID that owns them (Camera, Light, Material's node tree, World's node tree, Scene) and the import
// joins them again. Node sockets are named by their identifier here; the .blend has them by position (inputs[0]), which
// the exporter and importer translate. Nodes are named as the exporter names them (Blender's default name of the type,
// ".001" for the next of the same type, in the tree's order: nodetree_node_name).
//
// Values are typed: floats, ints, booleans (keys constant, as Blender's discrete curves) and enums (constant too; the
// curve holds Tlender's value, the .blend Blender's enum value, through each property's table). Properties of the
// scene (render, color management, World) belong to the scene's own action (Scene.scene_anim_action, owner TL_OWNER_SCENE).
//
// The interface finds a property by the address of the value a widget edits (animprop_find): any field drawn on a
// registered value becomes animatable without code of its own (ui_animprop.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "action.h"

struct Scene;

#define TL_OWNER_SCENE (-2) // the owner of the scene's properties (render, World): Scene.scene_anim_action

typedef enum AnimPropKind { APK_FLOAT = 0, APK_INT, APK_BOOL, APK_ENUM, APK_COUNT } AnimPropKind;
typedef enum AnimPropStore {
    APS_F32 = 0, APS_I32, APS_U8, APS_I8, APS_BOOL, APS_U32BIT, APS_U8BIT,
    APS_BOOL_INV,   // a bool stored inverted (a constraint's mute is !enabled)
    APS_BONE_EULER, // ptr: a Bone, mask: the axis of its Euler channel (bone_euler_get / set, rig.h)
    APS_COUNT
} AnimPropStore;
// What a change of the value asks the rest of the program to do (animprop_set marks it on the scene)
enum { APD_NONE = 0, APD_MODS = 1, APD_VISIBILITY = 2, APD_CAMERA = 4, APD_MATERIAL = 8, APD_WORLD = 16 };

typedef struct AnimPropRef {
    void* ptr;              // the value
    uint8_t store, kind;    // AnimPropStore, AnimPropKind
    uint8_t dirty;          // APD_*
    uint32_t mask;          // the bit of the bit stores
    float lo, hi;           // hard range (lo > hi: none)
    const int* enum_bl;     // APK_ENUM: Blender's value of each Tlender value (NULL: the same)
    int enum_count;
    const char* label;      // msgid of the property's name (N_)
} AnimPropRef;

// The property at a path of an owner (an object index or TL_OWNER_SCENE); false when the path names nothing.
bool animprop_resolve(struct Scene* s, int owner, const char* path, AnimPropRef* out);
float animprop_get(const AnimPropRef* r);
// Stores v (rounded for ints and enums, > 0.5 for booleans, clamped to the range); true when the value changed. The
// dirty flags of a change are added to Scene.animprop_dirty (animprop_flush handles them).
bool animprop_set(struct Scene* s, const AnimPropRef* r, float v);
static inline bool animprop_discrete(const AnimPropRef* r) { return r->kind == APK_BOOL || r->kind == APK_ENUM; }
// Turns the value read from a curve into the stored kind (rounded, clamped) without storing it. Keys: Blender rounds
// the curves of ints and booleans (FCURVE_INT_VALUES) when it evaluates them.
float animprop_quantize(const AnimPropRef* r, float v);
// The same for a driver's value, as Blender writes it to the property (BKE_animsys_write_to_rna_path; a driver's curve
// has no FCURVE_INT_VALUES): a boolean is true only above 1 - FLT_EPSILON (0.6, 0.9999 and every negative are false),
// ints and enums are cut toward zero (2.7 -> 2, -2.7 -> -2). Measured in Blender 5.3. A "switch" bone driving a hide
// with `1 - location*2` at its limit gives 0.56: shown in Blender (it was hidden here with the rounding of the keys).
float animprop_quantize_driven(const AnimPropRef* r, float v);
// What changed since the last call: modifiers touched (mods_touch), visibility recomputed (scene_colls_update).
void animprop_flush(struct Scene* s);

// --- The property behind a widget -------------------------------------------------------------------------------------
typedef struct AnimPropAt {
    int owner;                      // object or TL_OWNER_SCENE
    char path[TL_CURVE_PROP_LEN];   // the path without the array element
    int count;                      // array length (1: a single value, the path as is)
    int first;                      // the element at the address (a vector field drawn one element at a time)
    uint8_t kind;
} AnimPropAt;
// The registered property whose value lives at ptr (mask: the bit, for flags edited by bit; 0 otherwise). Materials are
// found through an object that uses them: `active` first (the Properties editor's), else the first one.
bool animprop_find(struct Scene* s, int active, const void* ptr, uint32_t mask, AnimPropAt* out);
// The path of element k of a found property (base + "[k]" for arrays).
void animprop_elem_path(const AnimPropAt* a, int k, char* out, int cap);
// Readable name of a property path ("Lâmpada > Potência", "Cubo > Subdivision > Níveis"), translated.
bool animprop_label(const struct Scene* s, int owner, const char* path, char* out, int cap);

// --- The scene's action ------------------------------------------------------------------------------------------------
// The scene's own curves (render settings, World): one action, no layers. create makes it ("SceneAction").
Action* animprop_scene_action(struct Scene* s, bool create);
// Values of the scene's curves at frame (anim_evaluate_scene calls it).
void animprop_evaluate_scene(struct Scene* s, float frame);

// --- Keys -------------------------------------------------------------------------------------------------------------
// Keys the current value of a property (every element of an array when elem < 0) on the layer (the scene's action for
// TL_OWNER_SCENE). Booleans and enums get constant keys. Returns the curves keyed, -1 when the layer can't be keyed.
int animprop_key(struct Scene* s, int owner, const char* path, int count, int elem, float frame, int layer);
// Removes the keys at frame (elem < 0: every element); returns how many.
int animprop_unkey(struct Scene* s, int owner, const char* path, int count, int elem, float frame, int layer);
// Removes the curves (Clear Keyframes); returns how many.
int animprop_clear(struct Scene* s, int owner, const char* path, int count, int elem, int layer);
// The state of a property on the layer at frame: 1 animated (a curve with keys), 2 keyed on this frame; 4 driven.
enum { APS_ANIMATED = 1, APS_KEYED = 2, APS_DRIVEN = 4 };
int animprop_state(const struct Scene* s, int owner, const char* path, int count, int elem, float frame, int layer);
// Paths of an owner starting with from (a renamed modifier: modifiers["Old"].) start with to instead: its curves on every
// layer and in its NLA strips' actions, its drivers and the driver variables that read them (Blender's
// BKE_animdata_fix_paths_rename).
void animprop_rename_prefix(struct Scene* s, int owner, const char* from, const char* to);
// The curve of a path on a layer (NULL).
FCurve* animprop_curve(struct Scene* s, int owner, const char* path, int layer, bool create);

// --- Node names (the .blend export's) ----------------------------------------------------------------------------------
struct NodeTree;
// Blender's default name of node i of a tree: the type's name, ".001", ".002"... for the next ones of the same type.
void nodetree_node_name(const struct NodeTree* t, int index, char* out, int cap);
int nodetree_node_by_name(const struct NodeTree* t, const char* name); // -1
const char* node_blender_default_name(const char* idname); // "Principled BSDF"; the idname when unknown
void animprop_escape_name(const char* name, char* out, int cap); // " and \ escaped, as names inside a path

// --- .blend: which ID a path belongs to --------------------------------------------------------------------------------
typedef enum AnimIdKind {
    AID_OBJECT = 0, // the object (and its custom properties, bones, constraints...)
    AID_DATA,       // its data (Camera, Light): path after "data."
    AID_MATERIAL,   // the node tree of the material in slot `slot`: path after "material_slots[k].material.node_tree."
    AID_SCENE,      // the scene: path as is
    AID_WORLD,      // the World's node tree: path after "world.node_tree."
} AnimIdKind;
// Splits a path: the ID it belongs to, the slot (AID_MATERIAL) and the path relative to that ID.
int animprop_id_of(int owner, const char* path, int* slot, const char** rel);
// Element of a trailing "[i]" (the base's length in *base_len), -1 when the path has none.
int animprop_path_elem(const char* path, int* base_len);
// Blender's value of an enum key / Tlender's value of a Blender one (the property's table; v as is without one).
float animprop_enum_to_blender(const AnimPropRef* r, float v);
float animprop_enum_from_blender(const AnimPropRef* r, float v);
