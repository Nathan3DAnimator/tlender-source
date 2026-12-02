// AnimGraph: a node graph that computes the pose of an armature every frame, as the animation graphs of game engines
// (Unreal's Anim Blueprints, Unity's Animator): clips (actions) played with their own clocks, blend spaces, state
// machines with conditioned transitions (crossfade or inertialization), per-bone layered blends, additive poses,
// mirroring, procedural nodes (two-bone IK, look at, bone offsets, spring "jiggle" chains) and value nodes driven by
// parameters. Parameters have a default value, can be keyed on the timeline (properties of the object's action) and,
// in live preview, are changed by the user or by keys, like a game.
//
// The graph is plain data (no pointers: undo copies it, files store it). Its runtime state (clip times, the active
// states, springs) lives in Scene.anim_rt, one instance per object using a graph. On the timeline the simulation is
// deterministic: moving forward steps it, jumping replays it from the start of the range.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"

struct Scene;

#define AG_MAX_NODES 96
#define AG_MAX_LINKS 192
#define AG_MAX_PARAMS 32
#define AG_MAX_IN 16      // inputs of a node (state machines and blend lists grow theirs)
#define AG_MAX_SAMPLES 16 // blend space samples, random clips
#define AG_MAX_SM 8       // state machines of a graph
#define AG_MAX_STATES 24
#define AG_MAX_TRANS 64
#define AG_MAX_CONDS 4
#define AG_NAME_LEN 32
#define AG_GRAPH_NAME_LEN 64

typedef enum AgSocket { AGS_POSE = 0, AGS_VALUE } AgSocket;

typedef enum AgNodeType {
    AGN_OUTPUT = 0,      // Output Pose
    // Pose sources
    AGN_CLIP,            // plays an action (rate, loop, start, mirror, in place)
    AGN_CLIP_TIME,       // an action's pose at a given time
    AGN_BLEND_SPACE_1D,  // clips placed on a line, blended by X (synced by phase)
    AGN_BLEND_SPACE_2D,  // clips placed on a plane, blended by (X, Y)
    AGN_RANDOM,          // a random clip of a list, picked again at every loop
    AGN_KEYED,           // the object's own keyed animation (the layers)
    AGN_REST,            // the rest pose
    // Blends
    AGN_BLEND,           // A to B by alpha
    AGN_BLEND_BOOL,      // true / false pose, crossfaded
    AGN_BLEND_INT,       // one of several poses by index, crossfaded
    AGN_LAYERED,         // a pose over a branch of bones (upper body over the legs)
    AGN_ADD_APPLY,       // base + additive * alpha
    AGN_ADD_MAKE,        // pose - reference = an additive pose
    AGN_STATE_MACHINE,   // one input per state
    AGN_MIRROR,          // left and right swapped
    AGN_SPEED,           // time scale of everything upstream
    // Procedural
    AGN_TWO_BONE_IK,     // a two-bone limb reaching a bone or a point
    AGN_LOOK_AT,         // a bone's axis aimed at a bone or a point
    AGN_TRANSFORM_BONE,  // rotation / location / scale added to a bone
    AGN_SPRING,          // a chain that lags and wobbles (jiggle)
    // Values
    AGN_PARAM,
    AGN_VALUE,
    AGN_MATH,
    AGN_MAP_RANGE,
    AGN_COMPARE,
    AGN_LOGIC,
    AGN_TIME,
    AGN_SMOOTH,          // follows its input with a critically damped spring
    AGN_OSCILLATOR,
    AGN_TYPE_COUNT
} AgNodeType;

typedef enum AgCategory { AGC_OUTPUT, AGC_SOURCE, AGC_BLEND, AGC_PROCEDURAL, AGC_VALUE, AGC_COUNT } AgCategory;

typedef struct AgSocketDef {
    const char* label;   // msgid
    int type;            // AgSocket
    float def, min, max;
} AgSocketDef;

typedef struct AgNodeDef {
    int type;
    const char* idname;  // file name
    const char* label;   // msgid
    int category;
    float width;
    int nin;             // fixed inputs (dynamic nodes add pose inputs after them)
    AgSocketDef in[8];
    int out;             // AgSocket of its output, -1: none (Output Pose)
    bool dynamic;        // pose inputs added by the user (blend by int) or by the states (state machine)
} AgNodeDef;

const AgNodeDef* ag_node_def(int type);
const AgNodeDef* ag_node_def_by_idname(const char* idname);
const char* ag_category_label(int category);
// The editor's colors of a category's header and of a socket type (IM_COL32 packing: r | g << 8 | b << 16 | a << 24).
uint32_t ag_category_color(int category);
uint32_t ag_socket_color(int type);

typedef enum AgParamType { AGP_FLOAT = 0, AGP_INT, AGP_BOOL, AGP_TRIGGER, AGP_TYPE_COUNT } AgParamType;

typedef struct AgParam {
    char name[AG_NAME_LEN];
    int type;            // AgParamType
    float value;         // default (triggers: 0)
    float min, max;
    // Live preview: keys move the value (key_up toward max / true, key_down toward min) at rate per second; a
    // trigger fires on key_up. ImGuiKey values, 0 = none.
    int key_up, key_down;
    float rate;
} AgParam;

typedef struct AgNode {
    int type;
    float x, y;              // top-left in the editor
    bool selected;
    char label[AG_NAME_LEN]; // "" = the type's name
    int action;              // clips: Scene.actions slot, -1
    int ival[4];             // per type (see animgraph.c)
    float fval[8];           // per type
    char bone[TL_BONE_NAME_LEN], bone2[TL_BONE_NAME_LEN], bone3[TL_BONE_NAME_LEN];
    int nin;                 // inputs shown (fixed + dynamic)
    float in[AG_MAX_IN];     // values of unconnected value inputs
    int sample_count;        // blend spaces / random: clips and their places
    int sample_action[AG_MAX_SAMPLES];
    float sample_pos[AG_MAX_SAMPLES][2];
} AgNode;

typedef struct AgLink {
    int16_t from, to, to_sock;
} AgLink;

typedef enum AgCompare { AGCMP_GREATER = 0, AGCMP_LESS, AGCMP_EQUAL, AGCMP_NOT_EQUAL, AGCMP_GREATER_EQ, AGCMP_LESS_EQ,
                         AGCMP_TRUE, AGCMP_FALSE, AGCMP_COUNT } AgCompare;
typedef enum AgBlendCurve { AGB_LINEAR = 0, AGB_SMOOTH, AGB_INERTIAL, AGB_COUNT } AgBlendCurve;

typedef struct AgCondition {
    int param;           // index, -1
    int op;              // AgCompare (triggers: fired)
    float value;
} AgCondition;

typedef struct AgTransition {
    int from, to;        // states; from -1 = any state
    float duration;      // seconds
    int blend;           // AgBlendCurve
    bool use_exit_time;
    float exit_time;     // normalized (a clip state: fraction of its length), else seconds
    int cond_count;
    AgCondition conds[AG_MAX_CONDS];
    bool interruptible;  // another transition may start during this one
} AgTransition;

typedef struct AgState {
    char name[AG_NAME_LEN];
    float x, y;
    float speed;         // time scale inside the state
} AgState;

typedef struct AgStateMachine {
    bool used;
    char name[AG_NAME_LEN];
    AgState states[AG_MAX_STATES];
    int state_count;
    int entry;
    AgTransition trans[AG_MAX_TRANS];
    int trans_count;
    int active_state, active_trans; // editor selection (-1)
    float view_x, view_y, zoom;
} AgStateMachine;

typedef struct AnimGraph {
    bool used;
    char name[AG_GRAPH_NAME_LEN];
    AgNode nodes[AG_MAX_NODES];
    int node_count;
    AgLink links[AG_MAX_LINKS];
    int link_count;
    AgParam params[AG_MAX_PARAMS];
    int param_count;
    AgStateMachine sms[AG_MAX_SM];
    int active;              // active node, -1
    float view_x, view_y, zoom;
    uint32_t revision;       // structure changes (the runtime restarts)
} AnimGraph;

// --- Graphs of the scene (slots) -------------------------------------------------------------------------------------
AnimGraph* scene_graph(struct Scene* s, int index);
int scene_add_graph(struct Scene* s, const char* name);      // with an Output node; -1 without memory
int scene_copy_graph(struct Scene* s, int src);
void scene_remove_graph(struct Scene* s, int index);         // objects using it lose it
void animgraph_init(AnimGraph* g, const char* name);
// Actions referenced by clips (the action module asks before freeing one).
int animgraph_action_users(const struct Scene* s, int action);
void animgraph_forget_action(struct Scene* s, int action);

// --- Editing ---------------------------------------------------------------------------------------------------------
int animgraph_add_node(AnimGraph* g, int type, float x, float y); // index, -1 when full (a state machine slot too)
void animgraph_remove_node(AnimGraph* g, int node);
// Links an output to an input (replacing the input's link). False for a type mismatch, a cycle or a full graph.
bool animgraph_link(AnimGraph* g, int from, int to, int to_sock);
void animgraph_unlink(AnimGraph* g, int to, int to_sock);
int animgraph_input_link(const AnimGraph* g, int to, int to_sock); // link index, -1
int animgraph_output_node(const AnimGraph* g);
int animgraph_socket_type(const AnimGraph* g, int node, int sock); // AgSocket of an input
const char* animgraph_socket_label(const AnimGraph* g, int node, int sock, char* buf, int cap);
int animgraph_add_param(AnimGraph* g, const char* name, int type); // unique name; index, -1
void animgraph_remove_param(AnimGraph* g, int index);
int animgraph_find_param(const AnimGraph* g, const char* name);
// Dynamic pose inputs (blend by int): add one / remove the last.
bool animgraph_add_input(AnimGraph* g, int node);
bool animgraph_remove_input(AnimGraph* g, int node);
// State machines (of an AGN_STATE_MACHINE node): states map to its inputs.
AgStateMachine* animgraph_node_sm(AnimGraph* g, int node);
int animgraph_add_state(AnimGraph* g, int node, const char* name, float x, float y);
void animgraph_remove_state(AnimGraph* g, int node, int state);
int animgraph_add_transition(AnimGraph* g, int node, int from, int to);
void animgraph_remove_transition(AnimGraph* g, int node, int trans);
void animgraph_touch(AnimGraph* g); // a change that needs the runtime restarted

// --- Runtime ---------------------------------------------------------------------------------------------------------
// Every object with a graph on: its pose at frame (after the layers, before the constraints).
void animgraph_evaluate_scene(struct Scene* s, float frame);
void animgraph_runtime_free(struct Scene* s);
void animgraph_runtime_reset(struct Scene* s); // every instance restarts (after undo, file load)
// Live preview: the object's graph runs in real time (dt seconds) with the live parameter values.
void animgraph_live_tick(struct Scene* s, int object, double dt);
void animgraph_set_live(struct Scene* s, int object, bool live);
bool animgraph_is_live(const struct Scene* s, int object);
// Live parameter values (the defaults or the animated values until the user changes them).
float animgraph_param_value(const struct Scene* s, int object, int param);
void animgraph_set_param_value(struct Scene* s, int object, int param, float value);
void animgraph_fire_trigger(struct Scene* s, int object, int param);

// What the editor shows of a running instance (false when the object has none).
typedef struct AgDebug {
    int state[AG_MAX_SM];        // active state of each state machine, -1
    int from_state[AG_MAX_SM];   // during a transition: where it comes from, else -1
    float trans_progress[AG_MAX_SM];
    float state_time[AG_MAX_SM];
    float clip_phase[AG_MAX_NODES]; // clips: 0..1 of their range
    float node_weight[AG_MAX_NODES]; // how much each node counted in the last update (0..1)
    float value[AG_MAX_NODES];   // value nodes: last value
    float blend_pos[AG_MAX_NODES][2]; // blend spaces: the evaluated position
    double time;                 // graph time (s)
} AgDebug;
bool animgraph_debug(const struct Scene* s, int object, AgDebug* out);
