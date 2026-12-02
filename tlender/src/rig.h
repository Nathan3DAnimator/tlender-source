// Rig primitives (Blender's, without Python): custom properties on objects and bones, drivers on any animatable
// channel, object constraints, and the evaluation graph that runs drivers, bone and object constraints in one order.
//
// Data lives in Scene.rig (plain arrays, saved in .tlend v14 and copied by undo); objects are referred to by index
// (remapped when objects are deleted or duplicated) and bones by name. A channel is addressed like an F-curve: a bone
// name ("" = the object), an AnimChannel and, for CH_PROP, a property name: a custom property, "con<i>" (the
// influence of constraint i of the bone or object) or "con<i>.w<j>" (the weight of target j of an Armature
// constraint).
//
// Evaluation (rig_evaluate, called by scene_update_world): one topological order of objects, bones (IK and Spline IK
// chains as one unit) and drivers, built once and kept until the structure changes (parents, targets, poles, chains,
// drivers). Dependency cycles are cut and reported (rig_cycle_count). Each unit remembers a hash of its inputs: when
// nothing it reads changed, it is not evaluated again. Drivers that only read properties run first, in one batch.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "action.h"
#include "armature.h"

typedef struct Scene Scene;

// --- Custom properties --------------------------------------------------------------------------------------------
#define TL_PROP_DESC_LEN 128
// The first three are the numbers a property is made with in the UI (value, limits, keys, drivers); the others come
// from .blend files (Blender's IDProperty types) and are kept as they are: text, arrays, groups of properties, lists of
// groups (Blender's IDP_IDPARRAY, a CollectionProperty) and references to datablocks.
typedef enum PropType {
    PROP_FLOAT = 0, PROP_INT, PROP_BOOL, PROP_STRING, PROP_ARRAY, PROP_GROUP, PROP_LIST, PROP_ID, PROP_TYPE_COUNT
} PropType;
#define PROP_NUMBER_TYPES 3 // PROP_FLOAT..PROP_BOOL: the types of the UI's new properties
static inline bool prop_type_is_number(int t) { return t >= 0 && t < PROP_NUMBER_TYPES; }
// CustomProp.pflags
enum {
    PROPF_NO_UI = 1,  // no UI data in the file (limits and description unset: Blender's raw IDProperty)
    PROPF_SINGLE = 2, // a 32-bit float (Blender's IDP_FLOAT; else IDP_DOUBLE), also of an array's elements
    PROPF_SYSTEM = 4, // Blender 5's system_properties (the add-ons' registered properties), else properties
    PROPF_EXACT = 8,  // `exact` holds the number as the file had it (an int past 2^24, a double)
    PROPF_BYTES = 16, // PROP_STRING: bytes (IDP_STRING_SUB_BYTE), not UTF-8 text
    PROPF_DESC = 32,  // the UI data has a description, empty or not (Blender tells "" from none)
};

typedef struct CustomProp {
    int object;                    // owner object
    char bone[TL_BONE_NAME_LEN];   // "" = the object itself, else a bone of its armature
    char name[TL_CURVE_PROP_LEN];
    int type;                      // PropType (int and bool values are kept whole)
    float value, def;              // current and default value
    float min, max;                // hard limits (the value is clamped)
    float soft_min, soft_max;      // the range of the slider
    char desc[TL_PROP_DESC_LEN];   // tooltip
    // Where it is: "" = on the owner, else inside a group or list, as Blender's path from the owner (["a"]["b"][2]).
    // The UI's lists, rig_props_of and rig_prop_find see only the owner's own (group ""): see rig_prop_children.
    char group[TL_CURVE_PROP_LEN];
    uint8_t sub;                   // PROP_ARRAY: the elements' PropType (FLOAT, INT, BOOL)
    uint8_t pflags;                // PROPF_*
    uint8_t sub_ui;                // Blender's rna_subtype of the UI data (PROP_COLOR, PROP_ANGLE...), kept
    uint16_t idflag;               // Blender's IDProperty.flag (library override flags), kept
    uint16_t idcode;               // PROP_ID: the datablock's kind, Blender's two letters ('O' | 'B' << 8 = an object)
    uint32_t data_off, data_len;   // in RigData.pdata: PROP_STRING its bytes, PROP_ARRAY doubles, PROP_ID the name
    int list_len;                  // PROP_LIST: its elements (the groups at group + ["name"][i])
    double exact;                  // PROPF_EXACT
    float step;                    // a .blend's UI step (0: unset, the template's), and precision (digits)
    uint8_t precision;
    // A .blend int property with enum items (4.1+): its data_off holds them as "id US name US desc US value US icon RS" (0x1f, 0x1e) per item
} CustomProp;

// --- Drivers ------------------------------------------------------------------------------------------------------
#define TL_DRIVER_VARS 16
#define TL_DRIVER_GEN_MAX 4 // the Generator modifier's polynomial order
#define TL_DRIVER_VAR_LEN 64 // Blender's DriverVar.name
#define TL_DRIVER_FMODS 4   // F-modifiers of the driver's curve after its Generator (Driver.fmod)
#define TL_DRIVER_EXPR_LEN 256

typedef enum DriverType { DRIVER_AVERAGE = 0, DRIVER_SUM, DRIVER_MIN, DRIVER_MAX, DRIVER_EXPR, DRIVER_TYPE_COUNT } DriverType;
typedef enum DriverVarType {
    DVAR_SINGLE_PROP = 0, // a channel or property's value (as keyed: before constraints)
    DVAR_TRANSFORM,       // a transform channel of an object or bone, in a space
    DVAR_ROT_DIFF,        // the angle between the world rotations of two targets
    DVAR_DISTANCE,        // the distance between two targets
    DVAR_CONTEXT,         // Blender's Context Property: a property of the active scene (t[0]: TL_OWNER_SCENE, prop)
    DVAR_TYPE_COUNT
} DriverVarType;
typedef enum DriverTransform {
    DT_LOC_X = 0, DT_LOC_Y, DT_LOC_Z, DT_ROT_X, DT_ROT_Y, DT_ROT_Z, DT_ROT_W, DT_SCALE_X, DT_SCALE_Y, DT_SCALE_Z,
    DT_SCALE_AVG, DT_COUNT
} DriverTransform;
// World; Transform = the channels as keyed (no constraints); Local = after constraints, relative to the parent / rest;
// Pose = the armature's space (bones; world for objects).
typedef enum DriverSpace { DSPACE_WORLD = 0, DSPACE_TRANSFORM, DSPACE_LOCAL, DSPACE_POSE, DSPACE_COUNT } DriverSpace;
typedef enum DriverRound { DROUND_NONE = 0, DROUND_INT, DROUND_BOOL } DriverRound; // Driver.round
// Rotations of a Transform Channel (Blender's): Euler in the target's own order (Auto; XYZ for quaternion bones and
// objects), the quaternion, swing and twist about Y (the swing as pseudo-angles 2 asin), then the explicit orders and
// the other twist axes
typedef enum DriverRotMode {
    DROT_EULER = 0, DROT_QUATERNION, DROT_SWING_TWIST_Y, DROT_EULER_XYZ, DROT_EULER_XZY, DROT_EULER_YXZ, DROT_EULER_YZX,
    DROT_EULER_ZXY, DROT_EULER_ZYX, DROT_SWING_TWIST_X, DROT_SWING_TWIST_Z, DROT_COUNT
} DriverRotMode;

typedef struct DriverTarget {
    int object;                    // -1: none
    char bone[TL_BONE_NAME_LEN];   // "" = the object
    int channel;                   // Single Property: AnimChannel (CH_PROP: prop)
    char prop[TL_CURVE_PROP_LEN];
    int transform;                 // Transform Channel: DriverTransform
    int space;                     // DriverSpace (Transform Channel, Distance)
} DriverTarget;

// DriverVar.flags
enum {
    DVARF_SELF = 1,       // a `self...` reference of the expression (Blender's use_self): name is its text ("self['x']",
                          // "self.location[0]"), t[0] the property it reads on the driver's own owner; not a variable
                          // of Blender's (the .blend keeps only the expression)
    DVARF_VIEW_LAYER = 2, // DVAR_CONTEXT: the active view layer's property (else the active scene's)
};

typedef struct DriverVar {
    char name[TL_DRIVER_VAR_LEN];  // the name in the expression
    int type;                      // DriverVarType
    int rot_mode;                  // DriverRotMode (rotations of Transform Channel)
    DriverTarget t[2];             // Rotational Difference and Distance use both
    uint8_t flags;                 // DVARF_*
} DriverVar;

// F-modifiers of a driver's curve (Blender's FModifier, evaluated as fcurve_eval: the time modifiers last to first on
// the driver's value, then the curve, then the value modifiers in order). The Generator of Driver.gen_* comes first.
typedef enum DriverFModType {
    DFM_GENERATOR = 0, // p[0..7]: coefficients; order, mode (0 expanded, 1 factorised)
    DFM_FN_GENERATOR,  // p[0] amplitude, p[1] phase multiplier, p[2] phase offset, p[3] value offset; fn (DFN_*)
    DFM_LIMITS,        // p[0] min x, p[1] max x, p[2] min y, p[3] max y; use bits 1 2 4 8
    DFM_STEPPED,       // p[0] step, p[1] offset, p[2] start, p[3] end; use bits 1 (start) 2 (end), 4 (hold)
    DFM_NOISE,         // p[0] size, p[1] strength, p[2] phase, p[3] offset; mode (blend type), order (depth)
    DFM_ENVELOPE,      // p[0] reference, p[1] min, p[2] max; points (frame, min, max) in env[]
    DFM_COUNT
} DriverFModType;
enum { DFN_SIN = 0, DFN_COS, DFN_TAN, DFN_SQRT, DFN_LN, DFN_SINC }; // Blender's FCM_GENERATOR_FN_*
#define TL_DRIVER_ENV_MAX 8
typedef struct DriverFMod {
    uint8_t type;                  // DriverFModType
    bool mute, additive;
    bool use_range, use_influence; // Restrict Frame Range (range[0..1], blend in / out range[2..3]); Influence
    uint8_t order, mode, use;      // per type (above)
    float range[4], influence;
    float p[8];
    uint8_t env_count;
    float env[TL_DRIVER_ENV_MAX][3];
} DriverFMod;

typedef struct Driver {
    int object;                    // owner of the driven channel
    char bone[TL_BONE_NAME_LEN];
    int channel;
    char prop[TL_CURVE_PROP_LEN];
    int type;                      // DriverType
    char expr[TL_DRIVER_EXPR_LEN]; // DRIVER_EXPR: e.g. "clamp(var * 2, 0, 1)"; `frame` is the current frame
    DriverVar vars[TL_DRIVER_VARS];
    int var_count;
    bool enabled;
    bool use_curve;                // the curve maps the value (x: the driver's value, y: the result) when it has keys
    FCurve curve;
    // The curve's Generator modifier (Blender's, as Rigify's IK/FK switches use it: 1 - x): a polynomial of the driver's
    // value, expanded (c0 + c1 x + c2 x^2...) or factorised ((c0 x + c1)(c2 x + c3)...), replacing the value or added to
    // it. gen_order 0: none.
    uint8_t gen_order;             // 0..TL_DRIVER_GEN_MAX
    bool gen_factorised, gen_additive;
    float gen_coef[2 * TL_DRIVER_GEN_MAX];
    DriverFMod fmod[TL_DRIVER_FMODS]; // the rest of the curve's modifier stack, in order
    uint8_t fmod_count;
    bool use_self;                 // Blender's Use Self: `self` in the expression is the driven property's owner
    // The value written as Blender writes it to an int or boolean property that Tlender keeps as a float: an expanded
    // group's input (blend_import_anim.c, BlendFan) is a float input of the nodes inside. DROUND_INT: cut toward zero,
    // then into round_lo..round_hi when round_hi > round_lo; DROUND_BOOL: 1 above 1 - FLT_EPSILON, else 0.
    uint8_t round;
    float round_lo, round_hi;
    bool invalid;                  // Blender's "invalid" flag: a variable with no target made it run once (that variable
                                   // 0) and then leave the value alone; cleared when the graph is built again (rig_eval.c)
    bool select;                   // the driver editor's selection
} Driver;

// --- Object constraints (the bone constraints' types that apply to objects) ----------------------------------------
typedef struct ObjConstraint {
    int object;
    BoneConstraint c;              // target_obj names the target object (target: a bone of it when an armature)
} ObjConstraint;

typedef struct RigData {
    CustomProp* props;
    int prop_count, prop_cap;
    // The texts and arrays of the properties (CustomProp.data_off), appended to: a change writes new bytes, the old
    // ones stay until the file is saved and read again (or rig_props_compact). Each entry ends in a zero byte.
    uint8_t* pdata;
    uint32_t pdata_len, pdata_cap;
    Driver* drivers;
    int driver_count, driver_cap;
    ObjConstraint* ocons;          // grouped by object in stack order
    int ocon_count, ocon_cap;
    struct PoseInterp* interps;    // I22: the Pose Interpolators (pose_interp.h), by mesh object
    int interp_count, interp_cap;
    uint32_t revision;             // bumped by the rig_* functions that change the structure (the graph is rebuilt)
} RigData;

void rig_data_free(RigData* r);
bool rig_data_copy(RigData* dst, const RigData* src); // deep (driver curves); false without memory (dst empty)
void rig_touch(Scene* s);          // a change made directly on the data (names, targets): the graph is rebuilt
// Poses held from outside (the bone physics, rigphys.h): a pinned bone still runs its FK and constraints, then takes the
// pose given (armature space); its children, the constraints that target it and the drivers that read it are evaluated
// on it at the next rig_evaluate. rig_pin_animated gives the pose it had before the pin (the animated one). Kept in the
// armature's rig runtime: a rebuild of its structure lets them go (false when there is none yet).
bool rig_pin_set(Armature* a, int bone, const mat4* pose); // NULL: let it go
void rig_pin_clear(Armature* a);
int rig_pin_count(const Armature* a);
bool rig_pin_animated(const Armature* a, int bone, mat4* out);
bool rig_pins_changed(Armature* a); // a pin was set to another pose, added or let go since the last ask (and resets it)

// --- Cached playback (I9; rig_eval.c) -------------------------------------------------------------------------------
// With the memo on, a node of the graph that has to run takes its result from the last time it ran with the same
// inputs at the same frame (bone pose matrices, not vertices). Playing a range again finds everything; a changed key
// only makes the frames it reaches run again. The results are the same, bit for bit, as without it.
typedef struct RigMemoStats {
    bool on;
    int hits, misses;   // of the last rig_evaluate: nodes taken from the memo / computed and remembered
    long long hits_all, misses_all; // the same, added up since the program started
    int verify_bad;     // rig_memo_verify: remembered results that differed from the real ones (since it was turned on)
    int entries;        // results kept
    size_t bytes;
    int nodes, memo_nodes; // the graph's nodes, and the ones that may be remembered
} RigMemoStats;
void rig_memo_enable(Scene* s, bool on);
// Playing frame after frame: a constraint whose target is a bone below its owner (a wire whose bones each track their
// own child, the FNAF rigs of NovaBandit) reads that bone as the last frame left it, as Blender does (the wire drags
// behind); off (stopped, scrubbing, the background fill), it reads where the wire settles. Changing it evaluates again.
void rig_set_lag(Scene* s, bool on);
bool rig_memo_enabled(const Scene* s);
void rig_memo_clear(Scene* s);
void rig_memo_verify(Scene* s, bool on);       // tests: every hit is also computed and compared (no time saved)
void rig_memo_budget(Scene* s, size_t bytes);  // 0: 256 MB; over it the memo starts again
RigMemoStats rig_memo_stats(const Scene* s);

// --- Custom properties ----------------------------------------------------------------------------------------------
// New property with Blender's defaults (float 1.0, 0..1 soft, wide hard limits); the name made unique on its owner
// ("prop", "prop.001"). Returns its index, -1 without memory or for a reserved name ("con<i>").
int rig_prop_add(Scene* s, int object, const char* bone, const char* name, int type);
int rig_prop_find(const Scene* s, int object, const char* bone, const char* name);
void rig_prop_remove(Scene* s, int index);
// Renames a property, with its keys and the drivers that use it. False when the name is taken or reserved.
bool rig_prop_rename(Scene* s, int index, const char* name);
float rig_prop_clamp(const CustomProp* p, float v); // the type and the hard limits
// The properties of an owner (indices in Scene.rig.props), in order; returns how many (at most cap).
int rig_props_of(const Scene* s, int object, const char* bone, int* out, int cap);
bool rig_prop_name_reserved(const char* name);
// Owners of a .blend's properties that are not an object nor a pose bone, in CustomProp.bone (these never name a bone):
// the object's data (mesh, armature, camera, light, curve: its first user), a bone of the armature data (Blender's Bone,
// not the pose bone: TL_PROP_EDIT_BONE + its name) and a material (object TL_OWNER_SCENE, TL_PROP_MATERIAL + its name).
#define TL_PROP_DATA "\001"
#define TL_PROP_EDIT_BONE '\002'
#define TL_PROP_MATERIAL '\003'
// A .blend's Text datablock (Rigify's rig_ui.py...): a text property of the scene (object TL_OWNER_SCENE, bone
// TL_PROP_TEXT), named as the text, its lines joined by newlines, Blender's Text.flags in list_len and its file path in
// desc. The exporter writes it back as a Text (and the references to it resolve).
#define TL_PROP_TEXT "\004"
// The properties inside a group or list (their path: rig_prop_path), in order; returns how many (at most cap).
int rig_prop_children(const Scene* s, int index, int* out, int cap);
// Blender's path of a property from its owner (group + ["name"]); false when it does not fit.
bool rig_prop_path(const CustomProp* p, char* out, size_t cap);
// A property inside a group or a list (group = the path of the group it is in; "" = the owner's own): appended
// without a unique name (the file's own). type: PropType.
int rig_prop_add_in(Scene* s, int object, const char* bone, const char* group, const char* name, int type);
int rig_prop_find_in(const Scene* s, int object, const char* bone, const char* group, const char* name);
// The bytes of a text, array or ID name (NULL, *len = 0 without any); zero-terminated.
const uint8_t* rig_prop_data(const Scene* s, const CustomProp* p, uint32_t* len);
static inline const double* rig_prop_array(const Scene* s, const CustomProp* p, int* n) {
    uint32_t len = 0;
    const uint8_t* d = rig_prop_data(s, p, &len);
    *n = (int)(len / sizeof(double));
    return (const double*)d;
}
// New bytes of a property (copied into RigData.pdata); false without memory.
bool rig_prop_set_data(Scene* s, int index, const void* data, uint32_t len);
bool rig_prop_set_text(Scene* s, int index, const char* text);
bool rig_prop_set_array(Scene* s, int index, const double* v, int n);
// Appends src's bytes to dst's (merging two scenes' rig data); returns the offset src's data_off move by, or
// UINT32_MAX without memory.
uint32_t rig_pdata_append(RigData* dst, const RigData* src);

// --- Drivers --------------------------------------------------------------------------------------------------------
// Driver on a channel (the existing one when it has one), with one Single Property variable "var" and type Sum.
int rig_driver_add(Scene* s, int object, const char* bone, int channel, const char* prop);
int rig_driver_find(const Scene* s, int object, const char* bone, int channel, const char* prop);
void rig_driver_remove(Scene* s, int index);
int rig_driver_var_add(Scene* s, int driver, int type); // "var", "var_001"...; -1 when full
void rig_driver_var_remove(Scene* s, int driver, int var);
// The last evaluation's error of a driver (expression or a variable without target), NULL when fine.
const char* rig_driver_error(const Scene* s, int driver);
float rig_driver_last_value(const Scene* s, int driver); // before the curve
float rig_driver_var_value(const Scene* s, int driver, int var);
bool rig_driver_out(const Scene* s, int driver, float* value); // the driven value now (false: the driver has no output)
// The driven channel's value pointer (bone channel, object transform, custom property, constraint influence or
// Armature weight), NULL when it doesn't exist.
float* rig_channel_ptr(Scene* s, int object, const char* bone, int channel, const char* prop);
// Readable name of a channel ("Bone > Location X", "Cube > prop", "Bone > IK > Influence") into out.
void rig_channel_label(const Scene* s, int object, const char* bone, int channel, const char* prop, char* out, int cap);
// Shape keys of a mesh object (shapekey.h): the paths key_blocks["name"].value and eval_time point at the mesh's key
// values. The range a keyed or driven property value is held in: true for shape key values (the key's slider range) and
// the evaluation time (0..1048574).
bool rig_channel_range(const Scene* s, int object, const char* bone, const char* prop, float* lo, float* hi);
// A shape key renamed on mesh `mesh`: the curves and drivers of the objects using it follow.
void rig_shapekey_renamed(Scene* s, int mesh, const char* old_name, const char* new_name);
// Driver clipboard (Copy As New Driver / Paste Driver): a driver reading the copied channel.
void rig_driver_copy_as_new(int object, const char* bone, int channel, const char* prop);
bool rig_driver_clipboard_ready(void);
int rig_driver_paste(Scene* s, int object, const char* bone, int channel, const char* prop); // the new driver, -1

// --- Object constraints ---------------------------------------------------------------------------------------------
bool constraint_allowed_on_object(int type);
int rig_ocon_add(Scene* s, int object, int type);        // index in Scene.rig.ocons, -1
void rig_ocon_remove(Scene* s, int index);
void rig_ocon_move(Scene* s, int index, int dir);
int rig_ocons_of(const Scene* s, int object, int* out, int cap); // indices in stack order
int rig_ocon_slot(const Scene* s, int index);            // its position in its object's stack (the i of "con<i>")

// --- Child Of ------------------------------------------------------------------------------------------------------
// Set Inverse: the constraint keeps the owner where it is (computed now, from the current target). Clear: identity.
// bone -1: an object constraint (con = index in Scene.rig.ocons).
void rig_childof_set_inverse(Scene* s, int object, int bone, int con);
void rig_childof_clear_inverse(Scene* s, int object, int bone, int con);

// --- Evaluation -----------------------------------------------------------------------------------------------------
void rig_evaluate(Scene* s);
void rig_runtime_free(Scene* s);
void rig_invalidate(Scene* s);     // forget the hashes: everything is evaluated again (after loading, undo)
void rig_mark_dirty(Scene* s);    // keep the graph, evaluate every node again on the next rig_evaluate
// Dependency cycles found by the last build: how many nodes were cut, and a readable list of them.
int rig_cycle_count(const Scene* s);
const char* rig_cycle_text(const Scene* s);
bool rig_bone_in_cycle(const Scene* s, const Armature* a, int bone);
int rig_bone_unit(const Armature* a, int bone); // the unit of a bone in its plan (bones of shared chains share it), -1
typedef struct RigStats {
    int nodes, units, drivers, batch_drivers, cycles;
    int evaluated;                 // units and drivers evaluated by the last rig_evaluate (the rest were clean)
    int builds;                    // how many times the graph was built
    bool parallel;                 // the last rig_evaluate ran on the thread pool
    double ms;                     // and took this long
    double busy_ms;                // the last evaluation that evaluated something: its time and node count
    int busy_evaluated;
} RigStats;
RigStats rig_stats(const Scene* s);
// Parallel evaluation: the nodes run on the thread pool as soon as their predecessors are done (the result is the
// serial loop's, bit for bit), when the graph has no cycles and at least RIG_PARALLEL_MIN_NODES nodes, and the last
// evaluation ran at least that many (playback; idle and dragging stay serial). AUTO is the default; OFF / ON (any
// size, every time) are for tests and benchmarks.
enum { RIG_PARALLEL_AUTO = 0, RIG_PARALLEL_OFF, RIG_PARALLEL_ON };
#define RIG_PARALLEL_MIN_NODES 512
void rig_set_parallel(Scene* s, int mode);

// --- Profiler (Properties > Armature > Rig Profiler) -----------------------------------------------------------------
// While requested (the panel asks every frame it is drawn: the request lasts `seconds`), each evaluated bone FK,
// constraint and driver is timed (the graph then runs serially). Smoothed ms per evaluation and how often they ran.
void rig_profile_request(Scene* s, double seconds);
bool rig_profile_active(const Scene* s);
void rig_profile_reset(Scene* s);
enum { RIGPROF_BONE = 0, RIGPROF_CONSTRAINT, RIGPROF_DRIVER };
typedef struct RigProfItem {
    int kind;      // RIGPROF_*
    int object;    // the armature object (bones, constraints) or the driver's object
    int bone, con; // bone; constraint index on it (RIGPROF_CONSTRAINT: IK / Spline IK are their effector's)
    int driver;    // index in Scene.rig.drivers
    float ms;
    uint32_t runs;
} RigProfItem;
// The most expensive first (object -1: every armature). Returns how many.
int rig_profile_items(const Scene* s, int object, RigProfItem* out, int cap);

// --- Maintenance (scene.c and app.c call these) ---------------------------------------------------------------------
void rig_objects_removed(Scene* s, const int* remap, int old_count); // remap[i]: new index, -1 removed
void rig_objects_duplicated(Scene* s, const int* copy_of, int count); // copy_of[i]: the copy of object i, -1
void rig_object_renamed(Scene* s, const char* from, const char* to);
void rig_bone_renamed(Scene* s, int object, const char* from, const char* to);
void rig_bones_removed(Scene* s, int object); // properties and drivers of bones the armature no longer has

// --- Expressions (rig_expr.c) ---------------------------------------------------------------------------------------
// Blender's simple driver expressions: numbers, variables, `frame`, pi, True / False, + - * / // % ** (right
// associative, above unary minus), comparisons (chained), not / and / or, `a if cond else b`, and the functions
// min max abs fabs floor ceil trunc round int sqrt pow exp log (1 or 2 args) sin cos tan asin acos atan atan2
// radians degrees fmod sign clamp lerp smoothstep. Compiled once to a small stack bytecode.
#define TL_EXPR_CODE 192
typedef struct DriverExpr {
    uint8_t op[TL_EXPR_CODE];
    double arg[TL_EXPR_CODE];      // doubles: Python compares in double precision
    int count;
    int stack;                     // depth it needs
} DriverExpr;
// vars: the variable names (the expression's identifiers resolve to their index). On error: false, a message with
// the column (1-based) in err.
bool driver_expr_compile(const char* text, const char* const* vars, int var_count, DriverExpr* out, char* err, int err_cap);
// The `self` references of an expression (Blender's Use Self: "self['prop']", "self.location[0]"), without spaces, each
// once: the names of the DVARF_SELF variables it needs. Returns how many (at most cap).
int driver_expr_self_refs(const char* text, char (*out)[TL_DRIVER_VAR_LEN], int cap);
// NaN-free result; *ok false on a domain error (division by zero, sqrt of a negative...), which gives 0.
float driver_expr_eval(const DriverExpr* e, const float* vars, float frame, bool* ok);
// A driver's Generator (Driver.gen_*) on value, x being the driver's value before its curve.
float driver_generator(const Driver* drv, float x, float value);
// The driver's curve and F-modifiers (Blender's evaluate_fcurve_driver) on the driver's value x.
float driver_curve_value(const Driver* drv, float x);

// --- Typed rig properties (rig_animprop.c): what drivers and keys write besides rig_channel_ptr's floats ----------
// On a bone ("bone" set): "hide", "rotation_euler[i]" (an Euler bone's channel: Bone.rot_order > 0, the quaternion
// recomputed), "data.bbone_easein"... (the rest B-Bone values: Blender's Armature bones["x"]), "con<i>.<name>" (a
// constraint's mute, head_tail, distance... by Blender's property name). On an object (bone ""): "con<i>.<name>" of its
// object constraints. On the scene (TL_OWNER_SCENE): frame_current, frame_start, frame_end, render.fps.
struct AnimPropRef;
bool rig_prop_resolve(Scene* s, int object, const char* bone, const char* prop, struct AnimPropRef* out);
// Blender's name of a constraint property path's tail ("head_tail" of "con3.head_tail"): the table rig_prop_resolve uses
bool rig_con_prop_known(int con_type, const char* name);
// An Euler bone's rotation channel (rot_order's order): read (the driven value when the quaternion is still the one it
// gave) and written (the quaternion follows).
float bone_euler_get(const Bone* b, int axis);
void bone_euler_set(Bone* b, int axis, float v);
