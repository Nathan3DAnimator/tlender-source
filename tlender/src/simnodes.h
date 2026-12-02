// Simulation nodes (the Simulation workspace, EmberGen's and LiquiGen's node graphs): a node tree per scene
// (Scene.sim_tree, a plain NodeTree) whose nodes describe the simulations the scene already has — gas (smoke.h), liquid
// (liquid.h), deformable terrain (granular.h) and particles (particles.h) — and keep their objects and settings in step:
// the tree is not a new solver, it makes and maintains the domain objects, the emitters' settings, the force field
// empties, the colliders and the materials those solvers read.
//
// The graph (EmberGen's / LiquiGen's names, made again: nothing of JangaFX is used):
//   Shapes (Primitive shape, Object, Particles) -> Emitters (Gas emitter, Liquid emitter, Drain, Particle emitter)
//   -> a Simulation (Gas, Liquid, Deformable terrain, Particles) <- Forces (Noise, Wind, Vortex, Point force, Drag),
//   Colliders (with their shapes), Modifiers (Combustion, Dissipation, Turbulence, Whitewater, Liquid surface)
//   -> Outputs (Material: the domain's material in the Shader Editor; Export: OpenVDB / PLY files).
// The flow sockets (SOCK_SHADER with a SimFlowKind, nodes.h) only join sockets of the same kind; the Emitters, Forces,
// Colliders, Modifiers and Shapes inputs take many links (SOCKF_MULTI).
//
// What lives where: the nodes hold the "what" (the settings), the objects the "where" (move and scale them in the 3D
// view). A node that makes an object (a primitive shape, a force, a simulation's domain) keeps its name in Node.image;
// one that points at an object of the user (Object, Collider shapes) or a material keeps that name there too. Settings a
// node doesn't show stay as the Properties editor has them; a change made there to a setting a node shows comes back to
// the node (simtree_pull). Deleting a node that made an object deletes the object at the next sync.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "nodes.h"

struct Scene;

typedef enum SimNodeType {
    // Shapes (EmberGen's Node_Shape_*): the geometry an emitter or a collider uses
    SIM_NODE_SHAPE_PRIMITIVE = SIM_NODE_FIRST, // makes a primitive mesh (its exact shape for the gas solver)
    SIM_NODE_SHAPE_OBJECT,                     // a mesh or curve of the scene
    SIM_NODE_SHAPE_PARTICLES,                  // an object's particle systems (gas: spheres around the particles)
    // Emitters (Node_Emitter, Node_Drain, Node_Particles_Emitter)
    SIM_NODE_GAS_EMITTER,
    SIM_NODE_LIQUID_EMITTER,
    SIM_NODE_LIQUID_DRAIN,
    SIM_NODE_PARTICLE_EMITTER,
    // Forces (Node_Force_*): force field empties (physics.h) every simulation of the scene feels
    SIM_NODE_FORCE_NOISE,
    SIM_NODE_FORCE_WIND,
    SIM_NODE_FORCE_VORTEX,
    SIM_NODE_FORCE_POINT,
    SIM_NODE_FORCE_DRAG,
    // Colliders (Node_Collider)
    SIM_NODE_COLLIDER,
    // Modifiers of a solver (EmberGen's combustion / dissipation settings, LiquiGen's Node_Whitewater)
    SIM_NODE_COMBUSTION,
    SIM_NODE_DISSIPATION,
    SIM_NODE_TURBULENCE,
    SIM_NODE_WHITEWATER,
    SIM_NODE_LIQUID_SURFACE,
    // Solvers (Node_Simulation)
    SIM_NODE_GAS,
    SIM_NODE_LIQUID,
    SIM_NODE_TERRAIN,
    SIM_NODE_PARTICLES,
    // Outputs (Node_Shading, Node_Export_*)
    SIM_NODE_MATERIAL,
    SIM_NODE_EXPORT,
    SIM_NODE_END
} SimNodeType;
#define SIM_NODE_TYPE_COUNT (SIM_NODE_END - SIM_NODE_FIRST)

// The kinds of the flow sockets (SocketDef.kind): an output links only into an input of the same kind.
typedef enum SimFlowKind {
    SIMF_NONE = 0,
    SIMF_SHAPE,
    SIMF_EMIT_GAS,
    SIMF_EMIT_LIQUID,
    SIMF_EMIT_PARTICLES,
    SIMF_FORCE,
    SIMF_COLLIDER,
    SIMF_MOD_GAS,
    SIMF_MOD_LIQUID,
    SIMF_SIM,
    SIMF_COUNT
} SimFlowKind;

// What a node's Node.image names.
typedef enum SimNodeName {
    SIMN_NONE = 0,
    SIMN_OWNED_OBJECT, // an object the node made (and deletes with it)
    SIMN_OBJECT,       // an object of the user
    SIMN_MATERIAL,     // a material of the scene
    SIMN_PATH,         // a file path (Export: "//" = the .tlend's folder, #### = the frame)
    SIMN_PSYSTEM,      // Particle emitter: the name of the particle systems it keeps on its shapes
} SimNodeName;

// The solver a simulation node is (SIM_GAS...), -1 for the others.
enum { SIM_SOLVER_GAS = 0, SIM_SOLVER_LIQUID, SIM_SOLVER_TERRAIN, SIM_SOLVER_PARTICLES, SIM_SOLVER_COUNT };

const NodeDef* simnode_def(int type);
const NodeDef* simnode_def_by_idname(const char* idname);
int simnode_add_list(const NodeDef** out, int cap); // the Add menu's order
void simnode_init_defaults(Node* n);
bool simnode_input_available(const Node* n, int sock);
bool simnode_type_supported(int type);    // a type of this editor
const char* simnode_description(int type); // msgid: a short sentence (tooltips, the manual)
int simnode_name_kind(int type);          // SimNodeName
int simnode_solver(int type);             // SIM_SOLVER_*, -1
uint32_t simnode_flow_color(int kind);    // ImU32 of a flow kind (sockets and links)
// The tree the scene keeps, made when missing (empty); NULL without memory.
NodeTree* simtree_ensure(struct Scene* s);

// --- Keeping the scene in step ---------------------------------------------------------------------------------------
typedef struct SimSyncResult {
    int created, changed, removed; // objects made, objects whose settings changed, objects removed
    int freed[64], freed_count;    // meshes freed by the removed objects (the app releases their GPU buffers)
    char warning[200];             // the first problem (an emitter of a liquid into a gas solver...), "" none
} SimSyncResult;

// A hash of what the sync reads (types, values, names and links; not the nodes' places nor the selection).
uint64_t simtree_hash(const NodeTree* t);
// Brings the scene in step with the tree: makes the objects of new nodes (around `at`: the 3D cursor), writes every
// node's settings into its objects (only what changed: the simulations' caches stay when nothing did), removes the
// objects of deleted nodes and the simulation roles of objects no node uses any more. Returns true when something in
// the scene changed. Cheap when the tree didn't change (simtree_needs_sync is false).
bool simtree_sync(struct Scene* s, NodeTree* t, vec3 at, SimSyncResult* r);
bool simtree_needs_sync(const struct Scene* s, const NodeTree* t);
// A setting the Properties editor changed on an object a node keeps comes back to the node (true: a node changed).
bool simtree_pull(struct Scene* s, NodeTree* t);
// Forgets what was synced (a new scene, a file opened: the next sync starts over).
void simtree_runtime_reset(const struct Scene* s);

// The object of a node (its Node.image, of SIMN_OWNED_OBJECT / SIMN_OBJECT), -1.
int simnode_object(const struct Scene* s, const Node* n);
// The solver node a node feeds (following the flow links downstream), -1.
int simnode_solver_of(const NodeTree* t, int node);
// The solver's domain object (gas / liquid / terrain), -1.
int simnode_domain_object(const struct Scene* s, const NodeTree* t, int solver_node);
// Names changed / removed in the scene (scene_rename_object): the nodes follow.
void simtree_object_renamed(struct Scene* s, const char* old_name, const char* new_name);
void simtree_material_renamed(struct Scene* s, const char* old_name, const char* new_name);

// --- Making trees from the scene (templates, "Import from scene") --------------------------------------------------
// Nodes for the given objects' simulations (domains, emitters, colliders, fields, materials), put at (x, y) and below,
// bound to those objects. Returns the nodes added.
int simtree_adopt(struct Scene* s, NodeTree* t, const int* objects, int count, float x, float y);
// Every simulation object of the scene no node keeps yet.
int simtree_adopt_scene(struct Scene* s, NodeTree* t);

// The templates (the presets of the simulations, as trees): Add > Template of the editor.
typedef struct SimTemplate {
    const char* category; // msgid ("Fogo e fumaça", "Líquidos", "Terreno", "Partículas", "Do zero")
    const char* name;     // msgid
    const char* hint;     // msgid (may be NULL)
} SimTemplate;
int simtemplate_count(void);
const SimTemplate* simtemplate_at(int i);
// Makes the template's objects at `at` and their nodes in the tree (right of the existing ones); returns the nodes
// added (0: failed).
int simtemplate_apply(struct Scene* s, NodeTree* t, int index, vec3 at);
