// Armatures (Blender's armature data + pose): bones with a rest pose (head, tail, roll in armature space, as Blender's
// edit bones), a pose (location, quaternion, scale relative to the rest pose, as pose channels) and their keyframes.
// Also the Armature modifier (skinning by vertex groups) and the automatic weights of Ctrl+P (bone heat).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"
#include "rigphys_settings.h"

#define TL_BONE_NAME_LEN 64
#define TL_BONE_MAX_CONSTRAINTS 8
#define TL_MAX_BONE_COLLECTIONS 32
#define TL_BONE_COLORS 21 // 0: the default colors, 1..20: Blender's bone color sets (THEME01..20)
#define TL_BONE_COLOR_CUSTOM (-1) // Bone.color / pose_color: the custom colors (Blender's palette CUSTOM)

typedef enum ArmatureDisplay { ARM_OCTAHEDRAL = 0, ARM_STICK = 1, ARM_BBONE = 2 } ArmatureDisplay;

// Bendy Bones (Blender's B-Bones, armature_bbone.c): a bone with more than one segment bends along a Bézier curve from
// its head to its tail. The handles come from the connected parent / child (Automatic) or from custom handle bones.
#define TL_BBONE_MAX_SEGMENTS 32
typedef enum BBoneHandle { BBHANDLE_AUTO = 0, BBHANDLE_ABSOLUTE, BBHANDLE_RELATIVE, BBHANDLE_TANGENT } BBoneHandle;
typedef enum BBoneMapping { BBMAP_STRAIGHT = 0, BBMAP_CURVED } BBoneMapping; // Blender's Vertex Mapping
// Blender's Inherit Scale (eBone_InheritScaleMode, the DNA values): Full; Fix Shear (the parent's shear taken out, the
// volume kept); Average (the parent's volume scale, uniform); None (no parent scale); None (Legacy) (the parent's axes
// normalized, its shear kept); Aligned (the parent's scale along the bone's own axes).
typedef enum BoneInheritScale {
    BONE_INHERIT_SCALE_FULL = 0, BONE_INHERIT_SCALE_FIX_SHEAR, BONE_INHERIT_SCALE_AVERAGE, BONE_INHERIT_SCALE_NONE,
    BONE_INHERIT_SCALE_NONE_LEGACY, BONE_INHERIT_SCALE_ALIGNED, BONE_INHERIT_SCALE_COUNT
} BoneInheritScale;
// The shape values: the rest ones (Edit Mode: ease 1) and the pose ones (keyable: added to the rest, the scales
// multiply; ease 0). Keyed as bone properties named "bbone_curveinx"... (bbone_prop_names).
typedef struct BBoneCurve {
    float curve_in_x, curve_in_z, curve_out_x, curve_out_z;
    float roll_in, roll_out;
    float ease_in, ease_out;
    vec3 scale_in, scale_out;
} BBoneCurve;
#define TL_BBONE_PROPS 14 // the floats of a BBoneCurve, in order

// Bone constraints (Blender's), evaluated in the order of the stack after the pose channels, parents first. Targets
// are bones of the same armature (the usual control rig). Every one blends with its influence (keyable: an F-curve
// of the armature object's action with prop "con<i>" on the bone).
typedef enum ConstraintType {
    CON_NONE = 0,
    CON_IK,              // Inverse Kinematics: a chain reaches the target, bending toward the pole
    CON_COPY_LOCATION,
    CON_COPY_ROTATION,
    CON_COPY_SCALE,
    CON_COPY_TRANSFORMS,
    CON_DAMPED_TRACK,    // the bone's axis points at the target (shortest rotation)
    CON_LIMIT_LOCATION,  // in the bone's local (pose channel) space
    CON_LIMIT_ROTATION,
    CON_LIMIT_SCALE,
    CON_STRETCH_TO,      // aims and stretches the bone to the target, keeping its volume
    // Rig primitives (.tlend v14; rig.c evaluates them)
    CON_CHILD_OF,        // the target as a parent (with Set Inverse): the usual space switch
    CON_ARMATURE,        // several parents with weights (the bone skinned like a vertex)
    CON_TRANSFORMATION,  // a range of a target channel mapped onto a range of an owner channel
    CON_TRACK_TO,        // an axis points at the target, another one up
    CON_LOCKED_TRACK,    // an axis turns toward the target about a locked axis
    CON_LIMIT_DISTANCE,  // inside, outside or on a sphere around the target
    CON_MAINTAIN_VOLUME, // the other axes scale against the free one
    CON_ACTION,          // the pose of an action at the frame a target channel picks
    CON_SPLINE_IK,       // a chain laid along a Bezier through control bones
    // Motion tracking (movieclip.h): objects only
    CON_CAMERA_SOLVER,   // the owner moves with the solved camera of a movie clip (Blender's Camera Solver)
    CON_COUNT
} ConstraintType;

// Spaces of a constraint's owner and target (Blender's): world, the armature's (pose), the bone relative to its rest
// with the parent's effect (local with parent), or its own channels' space (local).
// CUSTOM: relative to another object or bone (space_obj, space_bone): Blender's Custom Space
typedef enum ConSpace {
    CON_SPACE_WORLD = 0, CON_SPACE_POSE, CON_SPACE_LOCAL_PARENT, CON_SPACE_LOCAL, CON_SPACE_CUSTOM, CON_SPACE_COUNT
} ConSpace;
// Child Of channels (bits of BoneConstraint.childof.channels).
enum { CHILDOF_LOC = 0x7, CHILDOF_ROT = 0x38, CHILDOF_SCALE = 0x1c0, CHILDOF_ALL = 0x1ff };
// Transformation and Action mixing; Limit Distance modes; Maintain Volume modes; Spline IK scale modes (Blender's).
typedef enum ConMix { MIX_REPLACE = 0, MIX_ADD, MIX_MULTIPLY, MIX_BEFORE, MIX_AFTER, MIX_COUNT } ConMix;
// How the Action constraint's pose combines with the owner (Blender's): before / after the owner's transform, with the
// full matrix, aligned scale, or channels split (locations add, rotations multiply, scales multiply).
typedef enum ActionMix { ACTMIX_BEFORE_FULL = 0, ACTMIX_BEFORE, ACTMIX_BEFORE_SPLIT, ACTMIX_AFTER_FULL, ACTMIX_AFTER,
                         ACTMIX_AFTER_SPLIT, ACTMIX_COUNT } ActionMix;
typedef enum LimitDistMode { LIMITDIST_INSIDE = 0, LIMITDIST_OUTSIDE, LIMITDIST_ON_SURFACE } LimitDistMode;
typedef enum VolumeMode { VOLUME_STRICT = 0, VOLUME_UNIFORM, VOLUME_SINGLE_AXIS } VolumeMode;
typedef enum SplineYScale { SPLINE_Y_NONE = 0, SPLINE_Y_FIT_CURVE, SPLINE_Y_BONE_ORIGINAL } SplineYScale;
typedef enum SplineXZScale { SPLINE_XZ_NONE = 0, SPLINE_XZ_BONE_ORIGINAL, SPLINE_XZ_INVERSE, SPLINE_XZ_VOLUME } SplineXZScale;
// Channels a target drives in Transformation / Action: location, rotation (Euler XYZ) or scale, X/Y/Z each.
typedef enum ConChannel { CONCH_LOC_X = 0, CONCH_LOC_Y, CONCH_LOC_Z, CONCH_ROT_X, CONCH_ROT_Y, CONCH_ROT_Z,
                          CONCH_SCALE_X, CONCH_SCALE_Y, CONCH_SCALE_Z, CONCH_COUNT } ConChannel;
#define TL_CON_LIST_MAX 8    // Armature targets / Spline IK controls
#define TL_CON_LIST_LEN 200  // their names, '\n' between them

enum { CON_UI_ACTIVE = 1, CON_UI_FROM_FILE = 0x80 }; // BoneConstraint.ui_flag
typedef struct BoneConstraint {
    int type;            // ConstraintType
    char name[32];
    bool enabled;
    uint8_t ui_flag;     // a .blend's: CON_UI_ACTIVE (the active one in the panel), CON_UI_FROM_FILE (else Tlender's)
    uint16_t ui_expand;  // a .blend's bConstraint.ui_expand_flag (its panel and subpanels open)
    float influence;     // 0..1
    char target[TL_BONE_NAME_LEN];  // target bone ("" = none)
    float head_tail;     // the target point: 0 the target's head, 1 its tail
    // IK
    char pole[TL_BONE_NAME_LEN];    // pole target bone ("" = none)
    float pole_angle;    // radians
    int chain;           // bones in the chain (0: up to the root)
    int iterations;
    bool use_tail;       // the chain's tip is the bone's tail (else its head)
    bool stretch;        // IK: the chain may stretch to reach
    // Copy / limit / track
    bool axis[3];        // copy: axes copied; limit: axes limited
    bool invert[3];      // copy: inverted axes
    bool offset;         // copy: added to the bone's own transform
    float min[3], max[3]; // limits (radians for rotation)
    int track;           // Damped Track: 0..5 = +X +Y +Z -X -Y -Z (Blender's TRACK_Y = 1 by default)
    float volume;        // Stretch To: 1 keeps the volume, 0 none
    // --- Rig primitives (.tlend v14) ---
    char target_obj[TL_BONE_NAME_LEN]; // target object by name: "" = the bone's own armature (target: a bone of it);
                                       // an armature object with a target bone name means that bone of it
    uint8_t owner_space, target_space; // ConSpace
    char space_obj[TL_BONE_NAME_LEN];  // CON_SPACE_CUSTOM: the object (by name) and bone ("": the object) of the space
    char space_bone[TL_BONE_NAME_LEN];
    union {
        struct { // Child Of
            uint16_t channels;   // CHILDOF_* bits (X Y Z of location, rotation, scale)
            bool set_inverse;    // pending: the next evaluation stores the parent's inverse (Blender's Set Inverse)
            mat4 inverse;        // identity when cleared
        } childof;
        struct { // Transformation (also Track To's up axis and Locked Track's lock axis: `up`)
            uint8_t from, to;    // 0 location, 1 rotation, 2 scale
            uint8_t map[3];      // the owner axis i takes the target axis map[i]
            bool extrapolate;
            uint8_t mix;         // ConMix: location / rotation add or replace, scale replace or multiply
            uint8_t up;          // Track To: up axis 0..2; Locked Track: locked axis 0..2
            bool target_z;       // Track To: the target's Z is up
            float from_min[3], from_max[3], to_min[3], to_max[3]; // rotations in radians
        } xform;
        struct { // Limit Distance
            float distance;      // 0: the distance at the first evaluation (Blender)
            uint8_t mode;        // LimitDistMode
        } dist;
        struct { // Maintain Volume (the volume: BoneConstraint.volume)
            uint8_t free_axis;   // 0..2
            uint8_t mode;        // VolumeMode
        } vol;
        struct { // Action
            char action[64];     // by name (Scene.actions)
            uint8_t channel;     // ConChannel of the target
            uint8_t mix;         // ActionMix (before, split channels by default)
            float min, max;      // the channel's range (radians for rotation)
            float frame_start, frame_end;
        } act;
        struct { // Armature (targets with weights) and Spline IK (control bones, root to tip)
            char names[TL_CON_LIST_LEN]; // bones of the target armature
            float weight[TL_CON_LIST_MAX];
            uint8_t y_scale, xz_scale;   // Spline IK: SplineYScale / SplineXZScale
            bool even;                   // Spline IK: even divisions (else the bones' rest proportions)
            bool use_ctrl_rot;           // Spline IK: the controls' Y axes set the curve's tangents and twist
        } list;
        struct { // Camera Solver: the clip (by name, Scene.tracking) or the scene's active clip
            char clip[64];
            bool active_clip;
        } solver;
    };
    // --- IK solver (.tlend v26) ---
    uint8_t ik_solver;   // IkSolverType
    bool ik_use_location, ik_use_rotation; // Standard: the goals (Blender's Position and Rotation)
    float ik_weight, ik_orient_weight;     // Standard: their weights
    // --- Blender's own options (.tlend v87, what imported rigs need to evaluate the same) ---
    uint8_t euler_order;   // Copy / Limit Rotation: RotOrder (rig_euler.h); 0: the owner's (Bone.rot_order)
    uint8_t mix;           // Copy Rotation: CopyRotMix; Copy Transforms: CopyXformMix (0: Replace)
    float power;           // Copy Scale: the target's scale to this power (0 counts as 1)
    bool uniform;          // Copy Scale: Make Uniform (the cube root of the volume on every axis)
    bool scale_add;        // Copy Scale: Offset adds the scales (Blender's 2.7 mode) instead of multiplying
    bool wrap_limit;       // Limit Rotation: Blender 4.2+'s limits (wrapped angles, the nearer bound); off: plain clamp
    bool limit_transform;  // Limit Location / Rotation / Scale: Blender's Affect Transform (flag2 LIMIT_TRANSFORM): G/R/S
                           // and the gizmo stop the channel at the limit (pose_limit_transform, rig_object_limit_transform);
                           // off: the channel goes past and only the result is clamped. On by default in Tlender (22/11/2026)
    bool remove_shear;     // Copy Transforms: Remove Target Shear
    float rest_length;     // Stretch To: Blender's Rest Length (0: the bone's length)
    uint8_t stretch_keep;  // Stretch To: 0 Swing (Y turned toward the target), 1 keep the X axis, 2 keep the Z axis
    uint8_t volume_mode;   // Stretch To: 0 XZ, 1 X, 2 Z, 3 none (the bulge: BoneConstraint.volume)
    bool bulge_min_on, bulge_max_on; // Stretch To: soft limits of the bulge
    float bulge_min, bulge_max, bulge_smooth;
} BoneConstraint;

// Copy Rotation's mixing (Blender's mix_mode values; Offset is the legacy one) and Copy Transforms' (Blender's)
typedef enum CopyRotMix { COPYROT_REPLACE = 0, COPYROT_OFFSET = 1, COPYROT_ADD = 2, COPYROT_BEFORE = 3, COPYROT_AFTER = 4 } CopyRotMix;
typedef enum CopyXformMix {
    COPYXF_REPLACE = 0, COPYXF_BEFORE = 1, COPYXF_AFTER = 2, COPYXF_BEFORE_SPLIT = 3, COPYXF_AFTER_SPLIT = 4,
    COPYXF_BEFORE_FULL = 5, COPYXF_AFTER_FULL = 6
} CopyXformMix;

// The IK constraint's solver: Blender's Standard IK (ik_solver.c; the default, and what .blend files import as) or
// Tlender's FABRIK of before v26 (keeps the FK twist; pole angle measured from the bend; files up to v25 open with it).
// The chain counts from the tip bone as in Blender: without "use tail", from the owner's parent.
typedef enum IkSolverType { IK_SOLVER_STANDARD = 0, IK_SOLVER_FABRIK = 1 } IkSolverType;

// The bone names of an Armature / Spline IK list: count, the i-th (out: TL_BONE_NAME_LEN), set from an array.
int con_list_count(const BoneConstraint* c);
bool con_list_get(const BoneConstraint* c, int i, char* out);
bool con_list_set(BoneConstraint* c, const char* const* names, int count); // false when they don't fit
bool con_list_add(BoneConstraint* c, const char* name, float weight);
void con_list_remove(BoneConstraint* c, int i);
void con_list_rename(BoneConstraint* c, const char* from, const char* to);
// Types whose target is a list (Armature, Spline IK), types with no target (limits, Maintain Volume).
bool constraint_uses_list(int type);
bool constraint_has_target(int type);
// Transformation: maps from and to location (0), rotation (1) or scale (2), with Blender's defaults for the ranges
// that change kind (scale ranges start at 1..1, the others at 0..0) and for the mix (scale replaces, the rest adds).
void constraint_xform_set_mode(BoneConstraint* c, int from, int to);

// Viewport shape of a pose bone: the bone itself, or a control drawn around it (Blender's custom shapes, built in).
typedef enum BoneShape {
    BSHAPE_BONE = 0, BSHAPE_CIRCLE, BSHAPE_SQUARE, BSHAPE_SPHERE, BSHAPE_CUBE, BSHAPE_DIAMOND, BSHAPE_ARROWS,
    BSHAPE_CROSS, BSHAPE_COUNT
} BoneShape;

// The auto-rig module of a meta-rig bone (autorig.h has the types, flags and defaults).
typedef struct RigModule {
    uint8_t type;        // RigModuleType
    uint8_t twist;       // arm, leg: RigTwist
    uint8_t segments;    // B-Bone segments, or twist bones per limb bone (2..)
    uint8_t pivot;       // spine: the joint of the torso pivot (1..bones-1)
    uint16_t flags;      // RigModuleFlags
    float stretch_max;   // arm, leg: how far the IK may stretch (1.25 = 25% longer)
    char target[TL_BONE_NAME_LEN]; // aim: the shared target ("eyes"); "": its own
} RigModule;

typedef struct Bone {
    char name[TL_BONE_NAME_LEN];
    int parent;          // bone index, -1: a root bone
    vec3 head, tail;     // rest pose, armature space
    float roll;          // radians, about the bone's Y axis
    bool connected;      // the head stays on the parent's tail
    bool deform;         // used by the Armature modifier
    // What the bone takes from its parent's pose (Blender's Relations panel): inherit_scale is a BoneInheritScale
    // (Full); hinge = Inherit Rotation off; no_local_location = Local Location off (the location channel in the
    // parent's axes, the armature's for roots); relative_parent = Relative Parenting (objects parented to the bone
    // follow its deformation, pose * rest^-1, instead of the posed tail).
    uint8_t inherit_scale;
    bool hinge, no_local_location, relative_parent;
    uint8_t rot_order;   // Blender's rotation mode as an Euler order for the constraints' "Auto" (RotOrder; 0: XYZ, a
                         // quaternion bone's); the channels themselves are always a quaternion here
    float euler[3], euler_q[4]; // runtime: an Euler bone's channels as drivers wrote them (bone_euler_set), valid while
                                // quat is still euler_q (rig.h)
    bool select, select_head, select_tail; // Pose Mode uses select; Edit Mode the joints too
    bool hide;
    bool hide_select;    // Blender's Selectable off (Bone.hide_select, BONE_UNSELECTABLE): shown, but clicks, boxes and
                         // Select All pass it by (armature_bone_selectable)
    float env_dist, rad_head, rad_tail, env_weight; // envelope (Envelope Weights)
    // Pose channel, in bone space: pose = parent pose * (parent rest^-1 * rest) * T(loc) * R(quat) * S(scale)
    vec3 loc;
    float quat[4];       // w, x, y, z
    vec3 scale;
    // Transform locks (Blender's): the channel axes that G / R / S leave alone
    bool lock_loc[3], lock_rot[3], lock_scale[3];
    // IK of the bone (Blender's pose bone IK panel), for the Standard IK solver: locked axes, limits, stiffness, stretch
    uint8_t ik_lock;     // bits x y z
    uint8_t ik_limit;    // bits x y z
    float ik_min[3], ik_max[3]; // radians (Blender: -180 and 180 degrees)
    float ik_stiffness[3];
    float ik_stretch;    // 0..1
    // Rigging
    BoneConstraint cons[TL_BONE_MAX_CONSTRAINTS];
    int con_count;
    int color;           // the bone's color set (Blender's edit bone color): 0..TL_BONE_COLORS-1 or TL_BONE_COLOR_CUSTOM
    int shape;           // BoneShape (built in)
    float shape_scale;   // relative to the bone's length
    bool shape_wire;     // the bone itself is hidden behind its built-in shape
    // Custom shape (Blender's): an object drawn in place of the bone in Pose and Object Mode (a mesh's edges and faces,
    // an empty's axes), named like the constraint targets (bone_shape.h), at the pose of shape_xform ("": the bone)
    // times T(shape_offset) R(shape_rotation, Euler XYZ) S(shape_scale_xyz, times the length with shape_bone_length).
    // The offsets also move a built-in shape.
    char shape_object[TL_BONE_NAME_LEN];
    char shape_xform[TL_BONE_NAME_LEN]; // Blender's Override Transform
    vec3 shape_offset, shape_rotation, shape_scale_xyz; // custom_shape_translation / rotation_euler / scale_xyz
    bool shape_bone_length;  // Scale to Bone Length
    bool shape_wireframe;    // Wireframe: the edges only (off: the faces solid with their outline)
    float shape_wire_width;  // Wire Width (Blender 4.2+), pixels
    // Blender 4.0+'s pose bone color: wins over color in Pose and Object Mode unless 0. Custom colors (normal, select,
    // active wires, 0..1) of the bone and of the pose bone.
    int pose_color;
    float color_custom[3][3], pose_color_custom[3][3];
    uint32_t collections; // bit i: in Armature.collections[i]
    // Mesh picking (meshpick.h): the bone a click on this bone's region of the mesh selects ("": the bone itself)
    char pick_bone[TL_BONE_NAME_LEN];
    // Bendy Bones
    int bbone_segments;  // 1: a plain bone
    int bbone_mapping;   // BBoneMapping
    float bbone_x, bbone_z; // B-Bone display size (half widths)
    BBoneCurve bbone_rest, bbone_pose;
    int bbone_handle_type[2];               // start, end: BBoneHandle
    char bbone_handle[2][TL_BONE_NAME_LEN]; // custom handle bones ("" none)
    uint8_t bbone_handle_scale[2]; // bits x, y, z: Scale In / Out multiplied by the handle's local scale
    bool bbone_handle_ease[2];     // Ease (and curve) In / Out multiplied by the handle's local Y scale
    bool bbone_inherit_end_roll;   // Blender's Inherit End Roll: + the start handle's Roll Out
    bool bbone_scale_easing;       // Blender's Scale Easing: ease and curve multiplied by Scale In / Out Y
    // Auto-rig (autorig.h): on a meta-rig the module that starts here; on a generated rig the bone's layer, kind and
    // place in its module (-1: none), and its button in the character picker (front view, x / z) once the rigger moved it
    RigModule rigmod;
    uint8_t rig_role, rig_kind, rig_index, rig_mtype; // RigRole, RigKind, chain index, RigModuleType
    int16_t rig_module;
    bool picker_custom;
    float picker[2];
    // Rig physics (rigphys.h, .tlend v74): the dynamics of the bone (a jiggle / spring bone) and its muscle and fat
    BoneDynamics dyn;
    BoneTissue tissue;
    // Runtime (armature_update): bone space -> armature space at rest and posed (after constraints); length
    mat4 rest, pose;
    float length;
    int bbone_offset;    // first matrix in Armature.bbone_mats (-1: not a B-Bone)
    int bbone_prev, bbone_next, bbone_next_auto, bbone_handle_index[2]; // handle bones (-1)
    uint64_t bbone_rest_key; // inputs of the rest shape in the block (0: none)
} Bone;

typedef struct BoneCollection {
    char name[TL_BONE_NAME_LEN];
    bool visible;
    // The rig panel (rig_panel.h, .tlend v73; Rigify's rigify_ui_row in a .blend): shown there or not, and its row
    // (collections of the same row sit side by side, in collection order; rows go up from 1)
    bool panel_show;
    int16_t panel_row;
} BoneCollection;

// The character picker's buttons (picker.h): the rigger's layout of an armature (.tlend v26).
#define TL_PICKER_LABEL_LEN 32
#define TL_PICKER_BONES_LEN 256 // bone names, a newline between them
typedef enum PickerShape { PSHAPE_ROUNDED = 0, PSHAPE_RECT, PSHAPE_CIRCLE, PSHAPE_DIAMOND, PSHAPE_LABEL, PSHAPE_TRIANGLE, PSHAPE_HEXAGON, PSHAPE_COUNT } PickerShape;
typedef struct PickerButton {
    uint8_t view;        // PICKER_FRONT / PICKER_SIDE
    uint8_t shape;       // PickerShape (PSHAPE_LABEL: only its text)
    bool own_color;      // the color below, else its first bone's
    bool select;         // the picker editor's selection
    float x, y, w, h;    // center and size in the armature's units (front: X, Z; side: Y, Z)
    float color[3];
    char label[TL_PICKER_LABEL_LEN];
    char bones[TL_PICKER_BONES_LEN];
} PickerButton;

// The face controls board of an armature the rigger built (face_rig.h: Add Selected / Detect; .tlend v89): a joystick
// per control bone, on the board in 0..1 (y down). None: the board of a rig generated with a face (face_gui_build).
#define TL_FACE_BOARD_MAX 48
typedef struct FaceBoardItem {
    char bone[TL_BONE_NAME_LEN];
    char label[32];
    float x, y, w, h;
    float range;   // how far the knob's edge moves the bone (m)
    uint8_t mode;  // FaceGuiMode: move, or the jaw's turn
    bool placed;   // moved by hand: the automatic layout leaves it
    bool select;   // the board editor's selection
} FaceBoardItem;

#define ARMATURE_NAME_SLOTS 2048 // armature_find_bone's index (rigs up to 1400 bones use it)
typedef struct Armature {
    bool used;
    int refcount;
    Bone* bones;
    int bone_count, bone_cap;
    int active;          // active bone, -1
    bool rest_position;  // Blender's Rest Position: the pose is ignored
    int display;         // ArmatureDisplay
    bool show_names, show_axes, in_front;
    bool show_shapes;    // pose bones with a shape draw it (Blender's Shapes overlay)
    BoneCollection collections[TL_MAX_BONE_COLLECTIONS];
    int collection_count, collection_active;
    // X-axis symmetry (armature_mirror.h): Edit Mode's X-Axis Mirror (Blender's Armature.use_mirror_x) and Pose
    // Mode's (Pose.use_mirror_x and use_mirror_relative: the mirror keeps its offset from the moved bone)
    bool use_mirror_x, pose_mirror_x, pose_mirror_relative;
    bool mesh_pick;      // Pose Mode clicks on the meshes it moves select their control bones (meshpick.h)
    // Auto-rig: a meta-rig names the rig object its Generate writes ("" or missing: a new one); a generated rig is tagged
    char autorig_target[TL_BONE_NAME_LEN];
    bool autorig_rig;
    // The character picker's layout (picker.h; none: the automatic one) and its editor's grid (0: no snapping)
    PickerButton* picker;
    int picker_count, picker_cap;
    float picker_grid;
    // The picker's background (0.20, sugestão #101; .tlend v90 "pkopt"): the character's silhouette (front and side) and
    // lines from each button to the bone it moves. Zero shows both (armatures from before too); color alpha 0: default.
    bool picker_no_sil, picker_no_links;
    float picker_sil_color[4];
    FaceBoardItem face_board[TL_FACE_BOARD_MAX]; // the rigger's face controls board (copied with the struct)
    int face_board_count;
    ArmDynamics dyn;     // the rig physics of the armature (rigphys.h, .tlend v74)
    // The character definition (charmap.h, plan item AM1): the roles of the bones, NULL until one is made. Plain data
    // for the pose and motion tools: the evaluation never reads it. Copied and freed with the armature.
    struct CharMap* charmap;
    uint32_t revision;   // bumped when the rest pose or the bone list changes
    struct RigArm* rig;  // runtime: the evaluation plan of the constraints (rig.c); not copied, freed with the data
    // Runtime: the B-Bones' matrices (armature_bbone_update), one block for the whole armature, grown, never per frame
    mat4* bbone_mats;
    int bbone_mat_count, bbone_mat_cap;
    uint64_t bbone_layout; // which bone sits where in the block (a change drops the cached rest shapes)
    // Runtime: armature_find_bone's name index (bone + 1 by name hash, 0 empty), rebuilt when a lookup misses it. Every
    // hit is checked against the bone's name, so a stale or copied table never gives a wrong bone (relatório #107: the
    // animation editors looked up each curve's bone by comparing every name).
    uint16_t name_slot[ARMATURE_NAME_SLOTS];
} Armature;

// The color set i (Blender's THEME01..15): normal, selected and active wire colors (0..1).
void bone_color_set(int set, float normal[3], float select[3], float active[3]);
const char* bone_color_name(int set); // msgid
// The wire colors a bone shows (Blender's effective bone color): in Pose and Object Mode (pose) the pose bone's unless
// it is 0, else the bone's; a set or the custom colors. False for the default colors (nothing written).
bool bone_display_colors(const Bone* b, bool pose, float normal[3], float select[3], float active[3]);
// The custom shape settings of a new bone (Blender's: no object, no offset, scale 1, Scale to Bone Length, wire 1 px).
void bone_shape_defaults(Bone* b);
// The shape's matrix in bone space: T(offset) R(rotation) S(scale_xyz * shape_scale, times the length with
// shape_bone_length), as Blender's draw_bone_update_disp_matrix_custom_shape.
mat4 bone_shape_local(const Bone* b);
// The shape's matrix in armature space, posed: the pose of shape_xform (or the bone's own) times bone_shape_local.
mat4 bone_shape_matrix(const Armature* a, int b);
// The custom shape (object, transform bone, offsets, flags, wire width) and the pose bone color of src on dst.
void bone_copy_display(Bone* dst, const Bone* src);
const char* bone_shape_name(int shape); // msgid
// The segments of a control shape (point pairs in bone space, the bone's length = 1); returns how many segments.
int bone_shape_lines(int shape, vec3* out, int cap);
#define TL_BONE_SHAPE_MAX_POINTS 256
const char* constraint_type_name(int type); // msgid
// A constraint with Blender's defaults for its type (name made unique on the bone). Returns its index, -1 when full.
int bone_constraint_add(Bone* b, int type);
void bone_constraint_remove(Bone* b, int index);
void bone_constraint_move(Bone* b, int index, int dir);
// The bone is shown: not hidden and in a visible collection (or in none).
bool armature_bone_visible(const Armature* a, int bone);
// The bone can be selected in the viewport: shown and Selectable (Bone.hide_select off).
bool armature_bone_selectable(const Armature* a, int bone);
int armature_collection_add(Armature* a, const char* name); // index, -1 when full
void armature_collection_remove(Armature* a, int index);
// The mirror of a bone by name (.L/.R, _L/_R, -L/-R, Left/Right, left/right), -1 when it has none.
int armature_mirror_bone(const Armature* a, int bone);
void bone_mirror_name(const char* name, char* out, int cap); // the name itself when it has no side

void armature_init(Armature* a);   // empty, used
void armature_free(Armature* a);
bool armature_copy(Armature* dst, const Armature* src);

// New bone with a unique name ("Bone", "Bone.001"...), rest pose head -> tail, identity pose. Returns its index, -1.
int armature_add_bone(Armature* a, const char* name, vec3 head, vec3 tail);
int armature_find_bone(const Armature* a, const char* name);
void armature_rename_bone(Armature* a, int bone, const char* name);
// Removes the bones with select set (children move to the removed bone's parent). Returns how many.
int armature_delete_selected(Armature* a);
// Parent of a bone (-1 clears). False when it would make a cycle.
bool armature_set_bone_parent(Armature* a, int bone, int parent, bool connected);
bool armature_bone_is_ancestor(const Armature* a, int ancestor, int bone);
// Edit Mode Extrude (E): a connected child from every selected tail; the new tails become the selection.
int armature_extrude(Armature* a);
void armature_select_all(Armature* a, int action, bool edit); // 0 select, 1 deselect, 2 invert
int armature_selected_count(const Armature* a);

// Rest matrix of a bone (Blender's vec_roll_to_mat3 + head): the bone's Y axis runs from head to tail.
mat4 bone_rest_matrix(vec3 head, vec3 tail, float roll);
// Roll that turns the bone's Z axis toward z (as close as possible).
float bone_roll_from_z(vec3 head, vec3 tail, vec3 z);
// Rest and pose matrices of every bone, from the rest pose and the pose channels, then the constraints.
void armature_update(Armature* a);
// The constraints on the FK pose matrices (rig.c; armature_update calls it). On its own an armature evaluates what it
// holds: targets in other objects and actions come from the last scene evaluation (rig_evaluate), which also runs the
// drivers and orders bones and objects together.
void armature_constraints(Armature* a);
void armature_rig_free(Armature* a); // the runtime plan (armature_free calls it)
// The pose matrices before the constraints (FK), for Snap FK to IK and visual keying comparisons.
void armature_update_fk(Armature* a, mat4* out);
// Pose channels of the bones (selected only, or all) set from their current pose matrices, constraints included
// (Blender's Apply Visual Transform): the bones keep their place with the constraints off.
void armature_apply_visual(Armature* a, bool selected_only);
void armature_pose_reset(Armature* a, bool selected_only, int channels); // KEY_* mask: Alt+G / Alt+R / Alt+S
// Pose matrix -> pose channel: the loc/quat/scale that put the bone at pose (armature space), given its parent's pose.
void armature_set_pose_matrix(Armature* a, int bone, mat4 pose);
// How a bone's channels become its pose on its parent's (Blender's BoneParentTransform): pose = rotscale * channel,
// with the channel's location through loc, then the axes scaled by post_scale. parent_pose: the parent's current
// pose (ignored for roots).
typedef struct BoneParentXf {
    mat4 rotscale, loc;
    vec3 post_scale;
} BoneParentXf;
void bone_parent_xf(const Bone* b, const Bone* parent, mat4 parent_pose, BoneParentXf* out);
mat4 bone_parent_xf_apply(const BoneParentXf* x, mat4 chan);   // channel matrix -> pose (armature space)
mat4 bone_parent_xf_unapply(const BoneParentXf* x, mat4 pose); // pose -> channel matrix (Blender's pose_to_bone)
// The same with the parent's current pose: a bone's channel matrix from a pose (armature space) and back.
mat4 armature_pose_to_local(const Armature* a, int bone, mat4 pose);
mat4 armature_local_to_pose(const Armature* a, int bone, mat4 local);
// The bone's deformation (pose * rest^-1): what Relative Parenting children and the Armature constraint follow.
mat4 bone_deform_matrix(const Bone* b);
// Matrix of the bone's parent space in armature space (parent pose * parent rest^-1 * rest; rest for roots).
mat4 armature_bone_base(const Armature* a, int bone);

// Armature modifier: moves the vertices of m (object space) by the pose. rel = mesh object world^-1 * armature
// object world. Groups are matched to deform bones by name; vertices without weights stay. out: vert_count points.
void armature_deform(const Armature* a, mat4 rel, Mesh* m, vec3* out);
// The same from other vertices than Mesh.co (the shape keys' result; in may be out: each vertex reads only itself).
void armature_deform_from(const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out);
// With Preserve Volume: dual quaternion skinning (Blender's, scaled bones taken at each vertex), on the CPU.
void armature_deform_from_ex(const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out, bool preserve_volume);
// Preserve Volume mixed per vertex with the plain matrices (plan item I20): blend[v] is how much of the dual
// quaternion result the vertex takes (1: all of it, 0: the matrices' result, as without Preserve Volume). The two
// are mixed in the armature's space. blend NULL: all dual quaternion.
void armature_deform_from_dq(const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out, const float* blend);
// The GPU's table for that mix: armature_deform_dq_table's, then the plain deformation matrices in the armature's
// space from slot 2 * mat_count + 2 on. Returns how many (3 * mat_count + 2).
uint32_t armature_deform_dq_table_blend(const Armature* a, mat4 rel, const DeformLayout* l, float (*out)[12]);
// The modifier's matrix table of m (kept on the mesh, rebuilt when the groups, the bones or their deform settings
// change), with the influences and the B-Bone mapping brought up to date. NULL when nothing deforms.
const DeformLayout* armature_deform_layout(const Armature* a, mat4 rel, Mesh* m);
void armature_deform_layout_free(DeformLayout* l); // its arrays (mesh_free frees the mesh's)
// The table's matrices: rows of 3 x 4 in the mesh object's space, l->mat_count of them.
void armature_deform_matrices(const Armature* a, mat4 rel, const DeformLayout* l, float (*out)[12]);
// Preserve Volume on the GPU (skin.comp): per matrix of the table two slots of 12 floats (quaternion, dual part, the
// scale matrix rows and a scaled flag), then the armature space from the mesh's and back; returns the slots written
// (2 * mat_count + 2).
uint32_t armature_deform_dq_table(const Armature* a, mat4 rel, const DeformLayout* l, float (*out)[12]);
// What those matrices depend on in the armature: the poses of the bones the groups use (and their B-Bone shapes). A
// bone that deforms nothing on this mesh does not change it.
uint64_t armature_deform_key(const Armature* a, const DeformLayout* l);
// Ctrl+P weights: groups named after the deform bones are created (when missing) and filled. rel as above.
// AUTO: Blender's bone heat (heat diffusion over the surface from the closest bones), ENVELOPE: bone envelopes,
// EMPTY: only the groups. Returns the number of groups touched.
typedef enum WeightMethod { WEIGHTS_EMPTY = 0, WEIGHTS_ENVELOPE, WEIGHTS_AUTO } WeightMethod;
int armature_create_weights(const Armature* a, mat4 rel, Mesh* m, WeightMethod method);

// Automatic weights as a background job (armature_create_weights runs one and waits). It copies the bones and the
// mesh when it starts, so the scene may change meanwhile; the heat sources and the per-bone solves use every core.
// The weights come out limited like Blender's and summing to 1 per vertex; pieces of the mesh that see no bone take
// their closest bones instead of staying unweighted.
typedef struct WeightJob WeightJob;
WeightJob* weight_job_start(const Armature* a, mat4 rel, const Mesh* m); // NULL without memory
bool weight_job_done(WeightJob* j);
float weight_job_progress(WeightJob* j);       // 0..1
void weight_job_cancel(WeightJob* j);          // it stops soon (weight_job_done turns true)
// Waits for the job, then creates the groups named after the deform bones and fills them. Returns the number of
// groups filled: 0 when it failed, was cancelled or m no longer has the job's vertex count.
int weight_job_apply(WeightJob* j, Mesh* m);
void weight_job_free(WeightJob* j);            // cancels it when still running
// What to tell the user after weight_job_apply returned `filled` (mesh_changed: it was edited while the job ran, so the
// result was not applied).
typedef enum WeightOutcome {
    WEIGHT_OUTCOME_OK = 0,
    WEIGHT_OUTCOME_MESH_CHANGED,
    WEIGHT_OUTCOME_NO_DEFORM_BONE,
    WEIGHT_OUTCOME_NO_VERTS,
    WEIGHT_OUTCOME_FAILED,
} WeightOutcome;
WeightOutcome weight_job_outcome(const WeightJob* j, int filled, bool mesh_changed);
const char* weight_outcome_msg(WeightOutcome o); // msgid with one %s (the mesh object's name); NULL for OK

// --- Bendy Bones (armature_bbone.c) ---
// Blender's B-Bone defaults on a bone (1 segment, ease 1, scales 1, display 0.1).
void bone_bbone_defaults(Bone* b);
// The B-Bone settings of src on dst (segments, shapes, handles, flags, display size; not the name or the pose).
void bone_bbone_copy_settings(Bone* dst, const Bone* src);
// Blender's property names of the pose values ("bbone_curveinx"... "bbone_scaleout[2]"), TL_BBONE_PROPS of them, in the
// order of BBoneCurve; and the float i of a curve.
extern const char* const bbone_prop_names[TL_BBONE_PROPS];
float* bbone_curve_value(BBoneCurve* c, int i);
int bbone_prop_index(const char* prop); // -1 when not a B-Bone property
// The matrices of every B-Bone (armature_update calls it after the constraints): the rest and pose shapes and the
// deform matrices, only for bones with more than one segment. The rest shape is recomputed only when its inputs change.
void armature_bbone_update(Armature* a);
// segments + 1 joints of a B-Bone (bone space; Blender's PoseBone.bbone_segment_matrix), rest or pose; NULL when not one.
const mat4* armature_bbone_joints(const Armature* a, int bone, bool rest);
// segments + 1 deform matrices (armature space: rest point -> posed point at that joint; Blender's bbone_deform_mats).
const mat4* armature_bbone_deform_mats(const Armature* a, int bone);
// segments display matrices (bone space; a unit box y 0..1 x/z -1..1 times the display size covers each segment),
// the rest shape (Edit Mode, Rest Position) or the pose.
const mat4* armature_bbone_display(const Armature* a, int bone, bool rest);
// The two joints a point (armature space, rest) blends: index (0..segments - 1) and the weight of index + 1
// (Blender's PoseBone.bbone_segment_index), by the bone's mapping mode.
void armature_bbone_segment_index(const Armature* a, int bone, vec3 co, int* index, float* blend);
// The handle vectors and end rolls of a B-Bone, ease and offsets included (Blender's PoseBone.compute_bbone_handles).
void armature_bbone_handles(const Armature* a, int bone, bool rest, vec3* h1, float* roll1, vec3* h2, float* roll2);
// What armature_bbone_map_vertices depends on (0: not a B-Bone), for caching it.
uint64_t armature_bbone_mapping_key(const Armature* a, int bone);
// The segment index and blend of count vertices (co[verts[k]], to_arm takes them to armature space).
void armature_bbone_map_vertices(const Armature* a, int bone, mat4 to_arm, const vec3* co, const uint32_t* verts,
                                 uint32_t count, uint8_t* seg, float* blend);
// A point of the bone's bent shape: y along the bone (0..length at rest), x / z across, to bone space (the rest or the
// pose shape). A plain bone returns p.
vec3 armature_bbone_bend_point(const Armature* a, int bone, vec3 p, bool rest);

// Screen-space segment of every visible bone needs the armature object's world matrix; these give armature-space
// head and tail of the posed (or rest, in Edit Mode) bone.
vec3 bone_pose_head(const Bone* b);
vec3 bone_pose_tail(const Bone* b);
