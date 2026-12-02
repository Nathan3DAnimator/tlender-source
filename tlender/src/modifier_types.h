// The modifier types of Properties > Modifiers > Add Modifier, grouped like Blender 4.x/5.x's menu (Edit, Generate,
// Deform, Normals, Physics). Pure data: the UI (ui.c) draws the groups that have a type, adds and tells which an object
// already has. A new modifier: an entry in MODIFIER_TYPES (modifier_types.c), its settings in modifier.h, its defaults
// in modifier_defaults (modifier.c) and its evaluation in modifier_eval.c.
#pragma once
#include <stdbool.h>

#include "icons_raster.h"
#include "scene.h"

typedef enum ModifierGroup { MODG_EDIT = 0, MODG_GENERATE, MODG_DEFORM, MODG_NORMALS, MODG_PHYSICS, MODG_COUNT } ModifierGroup;

// The first three keep their values (tests and older code use them); the file stores the Blender id ("MIRROR").
typedef enum ModifierType {
    MOD_MESH_SEQUENCE_CACHE = 0, MOD_ARMATURE, MOD_WEIGHTED_NORMAL,
    MOD_ARRAY, MOD_BEVEL, MOD_BOOLEAN, MOD_MIRROR, MOD_SCREW, MOD_SOLIDIFY, MOD_SUBSURF, MOD_TRIANGULATE, MOD_WELD,
    MOD_DISPLACE,
    MOD_PARTICLE_SYSTEM, MOD_COLLISION, // Physics: the settings live in Scene.particles / Object.collision
    MOD_GRANULAR_TERRAIN, // Physics: Deformable Terrain (granular.h; the settings in the modifier, the state in its runtime)
    MOD_LIQUID,                          // Physics: liquid domain / flow / effector (Modifier.liquid, liquid.h)
    MOD_CLOTH, MOD_SOFTBODY, MOD_ROPE, // Physics, simulated stages (cloth.c): the settings in Modifier.cloth / .softbody / .rope
    MOD_GRASS,                           // Physics: Grass Field (grass.h; the settings in Modifier.grass, the roots in its runtime)
    MOD_TISSUE,                          // Deform: Muscles & Fat (rigphys.h; the settings on the bones and in Modifier.tissue)
    MOD_BURN, MOD_WET_LAYER,             // Physics (S4, burn.h): a burning front over the surface; the wet film over the materials
    MOD_MASK,                            // Generate: keeps a vertex group (mod_mask.c)
    MOD_SURFACE_DEFORM, MOD_MESH_DEFORM, // Deform: follow a target surface / a cage (mod_bind.c)
    MOD_VOXEL_FLUID,                     // Physics: voxel liquids and gases, Minecraft style (Modifier.voxel, voxel_fluid.h)
    MOD_DECIMATE, MOD_REMESH,            // Generate (plan item M7b): fewer faces (mod_decimate.c), a new quad mesh (mod_remesh.c)
    MOD_SHRINKWRAP, MOD_LATTICE,         // Deform (M7b): onto a target's surface, by a cage of control points (mod_wrap.c)
    MOD_NONLINEAR,                       // Deform (plan item I21): Bend, Twist, Flare, Squash, Sine, Wave (mod_nonlinear.c)
    MOD_CLUSTER, MOD_SOFT_MOD,           // Deform (I21): the vertices follow a handle, by weight / by distance (mod_cluster.c)
    MOD_DELTA_MUSH,                      // Deform (I21): smooths the deformation, keeps the rest's detail (mod_deltamush.c)
    MOD_WIRE, MOD_PROXIMITY_WRAP,        // Deform (I21): the mesh follows a curve (mod_wire.c) / a driver mesh (mod_proxwrap.c)
    MOD_SPLINE_WRAP,                     // Deform (I28): the object bent along a curve (mod_splinewrap.c)
    MOD_GEOMETRY_NODES,                  // Generate (plan item M2a): a geometry node group evaluated (geonodes.h)
    MOD_TENSION,                         // Edit (plan item I44): the mesh's squash and stretch as attributes (mod_tension.c)
    MOD_EDGE_SPLIT,                      // Generate: splits the mesh at sharp edges (mod_simple.c, Blender's Edge Split)
    MOD_TYPE_COUNT
} ModifierType;

typedef struct ModifierTypeInfo {
    const char* id;    // Blender's type name ("ARMATURE")
    const char* label; // msgid (Blender's names stay in English, like the other modifier names)
    int group;         // ModifierGroup
    IconId icon;
    const char* tip;   // msgid
    const char* default_name; // the new modifier's name in Blender ("Subdivision")
    bool only_one;     // one per object (kept in the object's or mesh's own fields)
} ModifierTypeInfo;

const ModifierTypeInfo* modifier_type_info(int type); // NULL when out of range
int modifier_type_from_id(const char* id);            // -1 when unknown
const char* modifier_group_name(int group);           // msgid
// Types of a group in table order (keep Blender's alphabetical order inside a group); returns the count.
int modifier_group_types(int group, int* out, int cap);
bool modifier_type_allowed(int type, const Object* o); // the object's type can have it (meshes)
bool modifier_present(int type, const Object* o);     // the object has one (the types kept once per object)
// The same with the scene, for the modifiers kept in the mesh (Weighted Normal: `Mesh.wn`) and the stack (Scene.mods).
bool modifier_present_in(const Scene* s, int type, const Object* o);
// The type deforms the vertices only (same topology): Armature, Displace.
bool modifier_type_deform_only(int type);
// A Physics item (Particle System, Collision): no stage of the mesh evaluation, its data is elsewhere.
bool modifier_type_physics(int type);
// On Cage (Blender's modifiers that support mapping): the type keeps its input's vertices as the first ones of its result,
// so Edit Mode can show and pick them on it (Subdivision, Mirror, Array, Solidify, Displace, Triangulate, Armature,
// Shrinkwrap, Lattice and the studio deformers of plan item I21).
bool modifier_type_cage(int type);
// I26: the type can act only on a selection (Modifier.sel_group): the deformers evaluated by the stack (not the Armature
// nor Muscles & Fat, deformed on the GPU) and the Bevel.
bool modifier_type_selectable(int type);
// I26: the type can be instanced on other objects (its settings are only its own: not the physics, the Armature, the
// Mesh Sequence Cache or the ones kept once per object).
bool modifier_type_instanceable(int type);
