// Material parameters and instances (the materials wave of 2026-11-14; Unreal's material parameters and Material
// Instances, Blender's group inputs):
// - A parameter is a Value or RGB node marked as one (prop[MATPARAM_PROP] = 1; those nodes have no properties of their
//   own, so the mark rides in the tree: .tlend, undo, copies). Its name is the node's label. "Expose as parameter" on an
//   unlinked input puts such a node on it, with the input's value. The Material tab lists them as plain fields: the
//   simple panel of a complex material (Marmoset, Arnold's presets).
// - An instance is a material whose tree follows another's (its parent, Material.instance_of) and that keeps its own
//   values for the parameters it overrides (by name). Variations of one look without copying the nodes: changing the
//   parent's nodes changes every instance; each instance only sets its numbers and colors. An instance's tree is a full
//   copy (renders, .blend and the engines see an ordinary material); its own node edits other than the overridden values
//   are replaced at the next sync. The mark and the links go in the .tlend ("minst" / "movr" lines after the material's
//   tree: an older Tlender reads them as an error, so the version moves with the merge).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "nodes.h"

struct Scene;
struct Material;

#define MATPARAM_PROP 3 // Node.prop index holding the parameter mark (Value and RGB nodes)
#define MATPARAM_MAX 64

bool matparam_is(const Node* n);
// The parameters of a tree (node indices, in node order); their count.
int matparam_list(const NodeTree* t, int* nodes, int cap);
// The parameter's name (its label, else "Valor" / "RGB" as a msgid: is_msgid).
const char* matparam_name(const NodeTree* t, int node, bool* is_msgid);
// The parameter of that name, -1.
int matparam_find(const NodeTree* t, const char* name);
// Marks a Value / RGB node as a parameter (or not). A name is given (the type's, unique) when it has no label.
bool matparam_set(NodeTree* t, int node, bool on);
// Puts a parameter node on an unlinked input (float, color or vector... only float and color), named after the input
// (made unique), holding its current value. The new node's index, -1 (linked, a shader, not a value input, tree full).
int matparam_expose(NodeTree* t, int node, int sock);
// The parameter's value (the RGB's color or the Value's number), 4 floats.
void matparam_get(const NodeTree* t, int node, float v[4]);
void matparam_put(NodeTree* t, int node, const float v[4]);

// A hash of what the tree computes: types, properties, values, images, labels and links (no positions, selection or
// view), so moving or selecting nodes changes nothing.
uint64_t material_tree_key(const NodeTree* t);

// The material is an instance (of a valid other material).
int material_parent(const struct Scene* s, int material); // the parent's index, -1
// A new instance of `parent`, named "<parent> Inst" (unique); its index or -1. An instance of an instance gets the same
// root (the chain stays one step deep).
int scene_add_material_instance(struct Scene* s, int parent);
bool material_overrides(const struct Material* m, const char* param);
// Overriding a parameter keeps the instance's value; not overriding takes the parent's back (at once).
void material_set_override(struct Scene* s, int material, const char* param, bool on);
// Every instance follows its parent: when the parent's tree changed (or the instance's own nodes were edited) the tree
// is copied again from the parent and the overridden values put back. A parameter whose value the instance edited
// becomes overridden. Bad parents (out of range, itself, a loop) make the material an ordinary one. Returns how many
// instances were rebuilt. Cheap when nothing changed (a hash per instance and parent): call it every frame.
int scene_sync_material_instances(struct Scene* s);
