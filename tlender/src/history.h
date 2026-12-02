// Construction history (plan item MI29; Maya's INPUTS: pCylinder1 -> polyCylinder1, polyBevel1, polyExtrudeFace1...;
// Cinema 4D's parametric objects). Pure scene data, no UI: the app records into it (app_history.c) and the Object
// menu / the side panel show it (ui_object_history.c).
//
// A mesh with history is the output of a list of nodes run in order: a primitive generator (type and parameters) and
// light operation nodes, each an Edit Mode operator of app_hs.h (HsCall: Bevel, Inset, Loop Cut, Extrude along
// normals...) with the vertices that were selected and the region of faces it worked on, or a tweak (vertices moved
// by G / R / S or a sculpt stroke: their offsets). Changing a parameter of any node runs the list again from the
// generator, so the nodes after it are redone on the new shape (Maya's "the bevel follows the new radius").
//
// What keeps it honest: out_key is the hash of the mesh as the history last made it. Before each recorded operator and
// before each redo the mesh is compared with it: only positions changed -> a tweak node is added; the topology changed
// outside the history (an operator not recorded, a delete, a join...) -> the history is "broken" and can no longer
// redo the mesh (it stays for Delete History, which drops it). Each recorded node is checked when it is added: run
// alone on a copy of its input it must give the mesh the live operator gave, bit for bit; otherwise the history is
// broken there instead of keeping a node that would redo something else.
//
// Default: off. Construction History (Edit > Construction History, Maya's status line toggle) records only while on;
// without it nothing is recorded, nothing is saved and every mesh behaves as before.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "app_hs.h"
#include "scene.h"

#define TL_HIST_MAX_NODES 256

typedef enum HistKind { HIST_OP = 0, HIST_TWEAK = 1 } HistKind;

typedef struct HistNode {
    uint8_t kind;          // HistKind
    uint8_t select_mode;   // SelectMode when it ran (shown; the replay uses the vertex selection)
    uint16_t number;       // the 1 of polyBevel1 (Maya's names; counted per kind in the mesh's history)
    HsCall call;           // HIST_OP: the operator and its settings (never Knife or Rip: their points are of the moment)
    uint32_t in_verts, in_faces; // the input's counts: the replay stops where they differ
    uint32_t ref_v[2];     // HIST_OP: the input's vertices the call names by position (Loop Cut's edge, Vertex Slide's
                           // target), so a changed shape upstream still finds them; UINT32_MAX: none
    uint32_t* sel;         // HIST_OP: the input's selected vertices
    uint32_t sel_count;
    uint32_t* region;      // HIST_OP: the input's faces the operator worked on (mesh_local.h)
    uint32_t region_count;
    uint32_t* tv;          // HIST_TWEAK: the moved vertices and their offsets
    vec3* td;
    uint32_t tcount;
} HistNode;

typedef struct MeshHistory {
    int mesh;              // slot in Scene.meshes
    int prim_type;         // PrimitiveType of the generator
    PrimParams prim;
    uint16_t prim_number;  // polyCylinder<1>
    HistNode* nodes;
    int count, cap;
    uint64_t out_key;      // history_mesh_key of the mesh as the history last made it
    bool broken;           // the mesh was changed outside the history: it can't be redone
} MeshHistory;

typedef struct HistorySet {
    MeshHistory* items;
    int count, cap;
} HistorySet;

// The hash of a mesh's topology and positions (bit for bit).
uint64_t history_mesh_key(const Mesh* m);

void history_set_free(HistorySet* hs);                 // NULL is fine
HistorySet* history_set_copy(const HistorySet* hs);    // deep copy (undo); NULL for NULL or empty
void history_node_free(HistNode* n);
bool history_node_copy(HistNode* dst, const HistNode* src);

// The mesh's history, NULL without one (or when the mesh slot is not in use any more).
MeshHistory* history_of(Scene* s, int mesh);
const MeshHistory* history_of_c(const Scene* s, int mesh);
// A history starting with the primitive generator, for a mesh just built by mesh_build_primitive_params (replaces an
// old one of the slot). NULL without memory.
MeshHistory* history_start(Scene* s, int mesh, PrimitiveType type, const PrimParams* p);
void history_remove(Scene* s, int mesh);               // Delete History: the mesh stays as it is
// The meshes of the scene that are gone (slots freed) lose their history; called by the app after big changes.
void history_prune(Scene* s);

// Runs the history into out (an empty mesh): generator, then each node. upto: how many nodes (-1: all). False with a
// node whose input does not match (err says which), or without memory.
bool history_run(const MeshHistory* h, int upto, Mesh* out, char* err, int err_cap);
// Runs one operation node on m (its input): the selection and the region of the node, then the operator.
bool history_run_node(const HistNode* n, Mesh* m);

typedef enum HistSync { HSYNC_SAME = 0, HSYNC_TWEAK, HSYNC_BROKEN } HistSync;
// Compares the mesh with what the history last made: the same; only positions changed (a tweak node added); or the
// topology changed (the history marked broken).
HistSync history_sync(Scene* s, MeshHistory* h);

// Adds an operation node: the operator `call` ran on `input` (the mesh before it, with its selection) over the faces
// `region` (per face of input: 1) and gave the scene's mesh. The node is run again on a copy of input: when that does
// not give the same mesh bit for bit, the history is marked broken and false comes back.
bool history_add_op(Scene* s, MeshHistory* h, const HsCall* call, const Mesh* input, const uint8_t* region, int select_mode);
// The last node's settings changed (Adjust Last Operation, F9): it is run again on its input and checked the same way.
bool history_update_last(Scene* s, MeshHistory* h, const HsCall* call, const Mesh* input);

// Runs the whole history again into the scene's mesh (after a parameter changed). Refused (false, err) when the history
// is broken, when the mesh has shape keys or vertex groups (they would be lost) or when a node's input no longer
// matches (the change is then not made: the caller restores the parameter). The faces' materials and the selection are
// kept when the counts are the same.
bool history_redo(Scene* s, MeshHistory* h, char* err, int err_cap);
// Takes a node out of the history and runs the rest (Maya: deleting polyBevel1). False (nothing changes) when a later
// node no longer fits.
bool history_delete_node(Scene* s, MeshHistory* h, int node, char* err, int err_cap);

// Names as Maya shows them: "polyCylinder1", "polyBevel2", "polyTweak1" (generator: node -1).
void history_node_name(const MeshHistory* h, int node, char* out, int cap);
// The HsOp a node of this kind can be: the operators the history records (Knife and Rip are not).
bool history_op_recordable(int op);

// .tlend: an optional block at the end of the file, only when a mesh has history (fileio.c, "meshhist"). The operator's
// settings are written as the bytes of HsCall with its size and HIST_CALL_LAYOUT: a file from a build whose HsCall is
// laid out differently opens with the history marked broken (the mesh itself is always in the file).
#define HIST_CALL_LAYOUT 1
