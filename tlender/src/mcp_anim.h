// The animation core of the MCP tools (MCP fase 2, F6; notas-dev/mcp-modelagem-auditoria.md "Fase 2: contratos"):
// what a channel named by the AI is, its keys parsed and validated before anything is written, raw key writes on one
// layer's action, key edits, and the scene seen at another frame without changing it (render_view's "frame").
// mcp_anim.c (pure part: tested directly) and mcp_tools_anim.c (set_keys, get_keys, edit_keys, shape_keys). Main
// thread only; no GPU (the renderer follows Action.revision, Mesh/ShapeKeys revisions and the evaluated scene).
//
// Units the AI sees, everywhere in F6: frames as numbers (fractional allowed), object rotation in degrees (Euler XYZ,
// stored in radians), bone rotation as a quaternion [w,x,y,z] (or "rotation_euler" in degrees, converted), locations
// in the owner's space (object: its parent's; bone: the bone's rest space, as Blender's pose channels), shape key values
// as stored (slider range). Keys written by these tools are the curve's own values on the chosen layer (default the
// active one): unlike insert_keyframes they are not solved against the layers above or below, so what the AI writes is
// what get_keys reads back.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "action.h"
#include "math3d.h"
#include "mcp.h"

struct Scene;

// --- Limits (per call) ----------------------------------------------------------------------------------------------
#define MCP_ANIM_MAX_FRAME 1048574.0f // |frame| (Blender's MAXFRAME); larger, NaN or infinite is refused
#define MCP_ANIM_MAX_KEYS 200000u     // keys written by one set_keys (all curves of the target together)
#define MCP_ANIM_KEY_PAGE 2000u       // get_keys: keys per page by default
#define MCP_ANIM_KEY_PAGE_MAX 50000u
#define MCP_ANIM_MAX_SAMPLES 512u     // get_keys "values_at": frames evaluated per call
#define MCP_ANIM_MAX_VALUE 1.0e7f     // |value| of a key (any unit); larger, NaN or infinite is refused
#define MCP_ANIM_FPS_MIN 1.0f         // set_frame "fps"
#define MCP_ANIM_FPS_MAX 240.0f
#define MCP_ANIM_FRAME_EPS 0.01f      // two keys closer than this are on one frame (fcurve_find_key's threshold)

_Static_assert(MCP_ANIM_KEY_PAGE <= MCP_ANIM_KEY_PAGE_MAX, "default page within the maximum");

// --- A channel named by the AI --------------------------------------------------------------------------------------
// "channel" strings: location, rotation, scale, and one axis of them (location.x, rotation.z, scale.y; bones also
// rotation.w); bones also rotation_euler (degrees in, quaternion curves written); "shape_key:<name>" (a mesh object's
// key, never the Basis: its value curve key_blocks["<name>"].value on the object's action); "prop:<name>" (a named
// property: an AnimGraph parameter or a constraint's influence, as anim_key_prop). Omitted in get_keys / edit_keys:
// every curve of the object (bone "") or of the bone.
typedef enum McpAnimKind { MCP_AK_OBJECT = 0, MCP_AK_BONE, MCP_AK_SHAPE_KEY, MCP_AK_PROP } McpAnimKind;
typedef enum McpAnimGroup {
    MCP_AG_ALL = 0, // every curve of the owner (bone "" or the bone): reading and edits only
    MCP_AG_LOCATION, MCP_AG_ROTATION, MCP_AG_ROTATION_EULER, MCP_AG_SCALE, MCP_AG_VALUE
} McpAnimGroup;

typedef struct McpAnimTarget {
    int kind;                         // McpAnimKind
    int object;                       // the object whose action holds the curves (the armature object for bones)
    int bone;                         // MCP_AK_BONE: the bone's index in object_armature, else -1
    char bone_name[TL_CURVE_BONE_LEN];
    char prop[TL_CURVE_PROP_LEN];     // SHAPE_KEY: shapekey_value_path(name); PROP: the name as given
    int shape_key;                    // SHAPE_KEY: the key's index in Mesh.sk (>= 1), else -1
    int group;                        // McpAnimGroup
    int axis;                         // -1 the whole group, 0 x, 1 y, 2 z, 3 w (bone rotation only)
    int curve_count;                  // curves one key writes: 3 (location, scale, object rotation), 4 (bone rotation
                                      // and rotation_euler), 1 (one axis, shape key, prop), 0 for MCP_AG_ALL
    int channels[4];                  // AnimChannel of each curve, in the order the values come (bone rotation: W X Y Z)
} McpAnimTarget;

// The target of arguments "object", "bone" (optional) and the channel string (NULL / "" allowed only when allow_all).
// 0 and *out set, or nonzero after mcp_fail with the fix: "\"Arm\" has no bone \"hand.L\" (get_bones lists them)",
// "rotation.w is a bone channel: object rotation is Euler (rotation.x/y/z, degrees)", "\"Cube\" has no shape key
// \"Smile\" (shape_keys add)", "the Basis has no value to key", "channel: location, rotation, scale, ... (got \"rot\")".
int mcp_anim_target(McpCall* c, const struct Scene* s, const char* channel, bool allow_all, McpAnimTarget* out);
// Whether a curve belongs to the target (bone name, channel, prop); for MCP_AG_ALL every curve of the owner.
bool mcp_anim_curve_matches(const McpAnimTarget* t, const FCurve* f);
// The channel string of a curve as the AI writes it ("location.x", "rotation.w", "shape_key:Smile", "prop:speed").
void mcp_anim_curve_name(const FCurve* f, bool bone, char* out, size_t cap);

// --- Enumerations by Blender's names ----------------------------------------------------------------------------------
// Upper or lower case accepted; -1 when unknown (the tool then fails listing the valid names).
// interpolation: CONSTANT LINEAR BEZIER SINE QUAD CUBIC QUART QUINT EXPO CIRC BACK BOUNCE ELASTIC (KeyInterp)
// easing: AUTO EASE_IN EASE_OUT EASE_IN_OUT (KeyEasing); handles: AUTO_CLAMPED AUTO VECTOR ALIGNED FREE PLATEAU
// (HandleType); type: KEYFRAME BREAKDOWN MOVING_HOLD EXTREME JITTER GENERATED (KeyType); extrapolation: CONSTANT LINEAR
// CYCLE CYCLE_OFFSET PINGPONG (Extrapolation; "cyclic": true is CYCLE on both sides).
int mcp_anim_interp_from(const char* s);
int mcp_anim_easing_from(const char* s);
int mcp_anim_handle_from(const char* s);
int mcp_anim_keytype_from(const char* s);
int mcp_anim_extrap_from(const char* s);
const char* mcp_anim_interp_name(int interp); // "BEZIER"...; NULL out of range
const char* mcp_anim_easing_name(int easing);
const char* mcp_anim_handle_name(int handle);
const char* mcp_anim_keytype_name(int type);
const char* mcp_anim_extrap_name(int extrap);

// --- Keys sent by the AI ----------------------------------------------------------------------------------------------
typedef struct McpKeyIn {
    float frame;
    float v[4];       // the curves' values in McpAnimTarget.channels order, already in stored units (radians,
                      // normalized quaternion in the hemisphere of the key before it)
    int8_t interp;    // KeyInterp, -1: the call's "interpolation" (default BEZIER)
    int8_t easing;    // KeyEasing, -1: the call's (default AUTO)
    int8_t handle;    // HandleType of both handles, -1: the call's (default AUTO_CLAMPED)
    int8_t type;      // KeyType, -1: KEYFRAME
} McpKeyIn;

// "keys": [[frame, v...], ...] (v: curve_count numbers; object rotation in degrees, rotation_euler in degrees, bone
// rotation [w,x,y,z]) or [{"frame":f, "value":v|[...], "interpolation"?, "easing"?, "handles"?, "type"?}, ...].
// Validates everything (count of values per key, finite, |frame| <= MCP_ANIM_MAX_FRAME, |value| <= MCP_ANIM_MAX_VALUE,
// zero quaternion, two keys on one frame, at most MCP_ANIM_MAX_KEYS / curve_count keys), converts the units, sorts by
// frame and makes consecutive bone quaternions continuous (dot < 0: negated). *out malloc'd: the caller frees it on
// every path. False after mcp_fail ("keys[4] has 2 values: location takes 3 (x, y, z)", "keys[2] and keys[7] are both
// at frame 12", "keys[0] rotation is the zero quaternion").
bool mcp_arg_keys(McpCall* c, const char* key, const McpAnimTarget* t, McpKeyIn** out, uint32_t* n);

typedef struct McpKeyWriteReport {
    uint32_t written;      // keys inserted or replaced (per curve: n keys x curve_count)
    uint32_t replaced;     // ...of them on a frame that already had a key
    uint32_t removed;      // keys removed by "replace": true (the existing keys between the first and last frame given)
    int curves_made;       // curves created
    bool action_made;      // the object had no action on that layer: one was made ("CubeAction", anim_object_action)
    float first, last;     // the frames given
} McpKeyWriteReport;

// Writes validated keys on the target's curves of the object's action on `layer` (anim_object_action create): each key
// by fcurve_insert_ex, then its easing / handles / type, fcurve_handles_recalc once per curve, action_touch once. replace:
// first removes that curve's keys in [first, last] that are not on a given frame. Returns false only without memory;
// the tool then restores the action it copied before (action_copy of the layer's action, or scene_remove_action when
// action_made) and fails with changed = false (rule 1 of mcp_tool_util.h). The layer must not be locked (the tool
// checks AnimLayer.lock first: "the layer \"Base\" is locked (unlock it or pass layer)").
bool mcp_anim_write_keys(struct Scene* s, const McpAnimTarget* t, int layer, const McpKeyIn* keys, uint32_t n, int interp,
                         int easing, int handle, bool replace, McpKeyWriteReport* rep);

// --- Key edits (edit_keys) --------------------------------------------------------------------------------------------
typedef struct McpKeyEdit {
    bool has_range;        // "range": [f0, f1] (inclusive, MCP_ANIM_FRAME_EPS); else "frames"; neither: every key
    float f0, f1;
    const float* frames;   // "frames": exact frames (the tool's parsed array; NULL: none)
    uint32_t frame_count;
    int interp, easing, handle, type; // -1: unchanged
    int pre, post;         // Extrapolation of the matched curves, -1: unchanged
    float move;            // frames added to the matched keys (0: none)
    float scale, pivot;    // frames scaled about pivot (scale 1: none; <= 0 refused)
    float value_add;       // added to the matched keys' values, in the curve's stored unit (0: none; object rotation:
                           // the tool converts degrees)
    bool delete_keys;      // remove the matched keys (exclusive with every other edit)
} McpKeyEdit;

typedef struct McpKeyEditReport {
    int curves;            // curves with at least one matched key (or changed extrapolation)
    uint32_t keys;         // keys matched
    float collision_frame; // mcp_anim_edit_check: where a moved key would land on a key not moved
} McpKeyEditReport;

// Before any write: false with msg when the edit is invalid on this data (no curve matches: "no keys of \"Cube\"
// location in 10..20 (get_keys lists them)"; a move or scale would put a key on a frame another key keeps: "moving by 5
// puts frame 10 on the key at 15: delete it first or move it too"; delete with another edit). Reads only.
bool mcp_anim_edit_check(const struct Scene* s, const McpAnimTarget* t, int layer, const McpKeyEdit* e,
                         McpKeyEditReport* rep, char* msg, size_t cap);
// The edit on the matched keys of the matched curves: fields set directly on the BezKeys (the keys' select bits are
// never touched: the person's selection stays), fcurve_sort_keep after moves, fcurve_handles_recalc and action_touch
// once per changed curve / action; empty curves left by delete removed (action_remove_empty_curves). Only after
// mcp_anim_edit_check passed; cannot fail.
void mcp_anim_edit_apply(struct Scene* s, const McpAnimTarget* t, int layer, const McpKeyEdit* e, McpKeyEditReport* rep);

// --- The scene at another frame without changing it (render_view "frame") ---------------------------------------------
// render_start_ex builds its RenderScene synchronously (render.c), so render_view: mcp_pose_save, anim_evaluate_scene
// (frame) + scene_evaluate(-1), texpaint_images_refresh, render_start_ex, then anim_evaluate_scene(frame_current) (the
// animated material, World and render properties back), mcp_pose_restore (the unkeyed changes of the transforms, poses
// and shape key values back exactly), scene_update_world + scene_evaluate(-1), mcp_pose_free; all in the call's first
// frame, no undo step. Limits (said in the answer when the scene has them): simulations (hair dynamics, particles,
// rigid bodies, AnimGraph state) and movies show the current frame's state, not the asked frame's.
typedef struct McpPoseSave {
    int object_count;
    float* obj;            // per object: loc xyz, rot xyz, scale xyz (9 floats)
    int bone_total;
    float* bone;           // per bone of every used armature slot in slot order: loc xyz, quat wxyz, scale xyz (10)
    int key_total;
    float* key;            // per shape key of every used mesh slot in slot order: value
} McpPoseSave;
// Ownership: the arrays are malloc'd by mcp_pose_save and freed by mcp_pose_free (the caller's struct, on the stack);
// call mcp_pose_free on every path, also when save failed (it frees what was made). False without memory.
bool mcp_pose_save(const struct Scene* s, McpPoseSave* out);
// Puts the saved values back; objects, armatures, bones and keys must be the same as at the save (same call, nothing
// added in between: the counts are checked and nothing is written when they differ).
void mcp_pose_restore(struct Scene* s, const McpPoseSave* p);
void mcp_pose_free(McpPoseSave* p);
