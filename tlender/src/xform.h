// Transform of the selection (G / R / S, the manipulators) with Blender's pivot points and transform orientations,
// without UI: the app's modal and the tests drive it. The View3D's modal (view3d.c, manip.c) turns the mouse into a
// move / rotation / scale; this applies it to objects, mesh vertices, edit bones or pose bones.
//
// Pivot point (Blender's tool_settings.transform_pivot_point): every element turns and scales about the common
// center (bounding box of the elements, 3D cursor, median, active element) or about its own (Individual Origins:
// object origins, islands of selected faces / edges, bone heads). Only Locations (use_transform_pivot_point_align):
// objects and pose bones keep their rotation and scale, only the locations move.
//
// Orientation (Blender's transform orientation slot): the axes of the constraints and the manipulators. Local and
// Gimbal constrain each object / pose bone along its own axes (Blender's setLocalConstraint); Normal with Individual
// Origins in Edit Mode, each island / bone along its own normal (checkUseAxisMatrix). Measured against Blender 5.1.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "scene.h"
#include "view3d.h"

// Active element of a mesh in Edit Mode (the last clicked), for the Active Element pivot and Normal orientation.
typedef enum XformActiveKind { XF_ACTIVE_NONE = 0, XF_ACTIVE_VERT, XF_ACTIVE_EDGE, XF_ACTIVE_FACE } XformActiveKind;

// Falloffs of the Edit Mode transform (Modo's; Blender's proportional editing is the radial one): how much of the
// move / rotation / scale each vertex takes. Radial: the selected vertices fully, the others by their distance to the
// nearest selected one (radius); Linear: the selected vertices by where they lie between start (fully) and end (not
// at all) - Rotate with it twists (Twist), Scale tapers (Taper).
typedef enum FalloffType { FALLOFF_NONE = 0, FALLOFF_RADIAL, FALLOFF_LINEAR, FALLOFF_TYPE_COUNT } FalloffType;
// the curve of the weight (Blender's PROP_* order): t = 1 full strength .. 0 none
typedef enum FalloffShape {
    FALLOFF_SMOOTH = 0, FALLOFF_SPHERE, FALLOFF_ROOT, FALLOFF_SHARP, FALLOFF_LIN, FALLOFF_CONSTANT, FALLOFF_SHAPE_COUNT
} FalloffShape;
typedef struct XformFalloff {
    int type;          // FalloffType
    int shape;         // FalloffShape
    float radius;      // radial, world units
    vec3 start, end;   // linear, world
} XformFalloff;
float falloff_shape_weight(int shape, float t);
const char* falloff_type_name(int type);   // msgid
const char* falloff_shape_name(int shape); // msgid
// Per vertex of m (model: its object matrix) the weight 0..1 of the falloff; returns how many are above 0.
uint32_t xform_falloff_weights(const XformFalloff* f, const Mesh* m, mat4 model, float* w);

typedef struct XformCtx {
    Scene* s;
    int mode;               // ObjectMode
    int object;             // the object in Edit / Pose Mode
    SelectMode select_mode; // Edit Mode of a mesh: the islands of Individual Origins are faces or edges
    const View3D* view;     // View orientation (NULL: Global)
    int active_kind;        // XformActiveKind of the mesh in Edit Mode
    uint32_t active_index;  // vertex, edge (Mesh.edges) or face
    // Multi-object Edit Mode: every object in the mode (object, the active one, among them); 0: only object
    const int* objects;
    int object_count;
    // Edit Mode of a mesh: the falloff (NULL or FALLOFF_NONE: only the selection, fully)
    const XformFalloff* falloff;
    // The click action center (PIVOT_CLICK): its point and axes (world), when one was clicked
    bool click_ok;
    vec3 click_co;
    vec3 click_axes[3];
} XformCtx;

// What a transform moves, saved at its start.
typedef struct Xform {
    int kind;               // 0 none, 1 objects, 2 mesh vertices, 3 edit bones, 4 pose bones
    int object;
    ModalMode mode;
    int pivot;              // PivotPoint of this transform
    bool only_loc;
    vec3 center;            // the common pivot
    // Elements: their centers (Individual Origins: each one's; else the pivot) and own constraint axes
    int elem_count, elem_cap;
    vec3* elem_center;
    vec3 (*elem_local)[3];  // Local / Gimbal axes of each object or pose bone (normalized world axes)
    vec3 (*elem_gimbal)[3];
    vec3 (*elem_normal)[3]; // Edit Mode, Normal with Individual Origins: each island's / bone's axes
    bool has_normal;
    // Objects
    vec3 *loc, *rot, *scale;
    mat4* parent;           // parent_mat at the start
    bool* skip;             // moves with a selected ancestor (not transformed itself)
    int obj_cap;
    // Mesh: saved vertices and the element (island) of each vertex, -1: its own center
    vec3* co;
    int* vert_elem;
    uint32_t co_count, co_cap;
    uint32_t* moved;        // the selected vertices (only they are written and updated: mesh_update_positions_verts)
    uint32_t moved_count, moved_cap;
    float* fw;              // with a falloff: per vertex its weight (moved then holds every vertex above 0)
    // Bones
    vec3 *bone_loc, *bone_scale, *head, *tail;
    float (*bone_quat)[4];
    float* roll;
    mat4* pose;
    // Pose Mode: the inverse of what the bone's constraints did at the start (Blender's pchan->constinv): the pose it
    // shows times the inverse of the pose of its own channels, inverted; identity without constraints. A move or turn
    // is put through it before it becomes the channels, so the constraints evaluated afterwards land the bone where
    // the mouse took it (#178: a bone with Child Of jumped away when grabbed, its parent's motion counted twice)
    mat4* pose_unfix;
    uint8_t* joint;         // Edit Mode: joints that move (1 head, 2 tail)
    uint8_t* moves;         // Pose Mode: 1 transformed, 2 transformed under a transformed parent (rotation about
                            // Individual Origins: Blender's BONE_TRANSFORM_CHILD)
    int bone_cap;
    // Curve points (Edit Mode of a curve): every point as it was, in spline order
    CurvePoint* cpts;
    int cpt_count, cpt_cap;
    // Multi-object Edit Mode: the other objects' transforms (the same pivot; each its own elements)
    struct Xform* sub;
    int sub_count;
} Xform;

const char* pivot_point_name(int pivot);           // msgid (N_)
const char* transform_orientation_name(int orient); // msgid (N_)

// The pivot of the selection for the scene's pivot point (Individual Origins: the median), false without one.
bool xform_center(const XformCtx* c, int pivot, vec3* out);
// Axes of an orientation (unit, world), the reference ones for the manipulator and the constraint keys.
void xform_axes(const XformCtx* c, int orientation, vec3 axes[3]);
// The orientation slots of a transform for view3d_modal_set_orientations: the scene's and the alternate one of the
// second key press (Global, or Local when the scene's is Global).
void xform_orientation_slots(const XformCtx* c, int types[2], vec3 axes[2][3]);

// Saves what the selection's transform changes and computes its elements. False when nothing is selected.
bool xform_begin(Xform* x, const XformCtx* c, ModalMode mode);
// Applies the View3D's current modal transform (from the saved start).
void xform_apply(Xform* x, const XformCtx* c, const View3D* v);
void xform_restore(Xform* x, const XformCtx* c);
void xform_free(Xform* x);

// The click action center: the point of the mesh under the ray (world) and its axes (Z = the face's normal, X along the
// face's longest edge there). False when the ray misses the mesh.
bool xform_click_center(const Mesh* m, mat4 model, vec3 ray_o, vec3 ray_d, vec3* co, vec3 axes[3]);

// Normal orientation of a mesh's selection in Edit Mode (Blender's getTransformOrientation_ex): axes in world
// space, false when nothing gives one. active: from the active element only (the Active Element pivot).
bool xform_mesh_normal_axes(const Mesh* m, mat4 model, SelectMode mode, int active_kind, uint32_t active_index,
                            bool active_only, vec3 axes[3]);
