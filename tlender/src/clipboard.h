// Ctrl+C / Ctrl+V buffers of the editors, without UI (one per kind of data, as Blender keeps one per editor):
// - objects: Blender's copybuffer.blend. The selected objects (with their meshes, armatures, materials, actions, rig
//   data) go to a .tlend in a folder (the app's: %APPDATA%\Tlender\copybuffer.tlend), so another Tlender running on
//   the machine pastes them too; this process keeps them in memory and writes the file on a thread, so copying a
//   heavy object returns at once;
// - Shader Editor nodes, AnimGraph nodes, a material, UVs: in memory (between materials, graphs, objects).
// The animation keys keep their own buffer (anim.h), the pose too (app_anim.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "animgraph.h"
#include "material.h"
#include "mesh.h"
#include "nodes.h"
#include "scene.h"

// --- Objects ---------------------------------------------------------------------------------------------------------
// The objects mask selects (NULL: all) into out (overwritten: an empty scene), with copies of what they use: meshes
// (shared ones stay shared), armatures, the materials of their slots, the actions of their base layer, custom
// properties, drivers and object constraints. A parent left out is dropped keeping the world transform; an Armature
// modifier on an armature left out keeps no object. False without memory (out empty).
bool scene_extract_objects(const Scene* src, const bool* mask, Scene* out);

// Copies the selected objects (Blender's view3d.copybuffer) into the buffer of folder dir. Returns how many (0: none
// selected, or an error in err).
int clipboard_objects_copy(const Scene* s, const char* dir, char* err, size_t err_cap);
// Pastes the buffer into s (Blender's view3d.pastebuffer): the objects of this process's last copy, or the file
// another Tlender wrote later. The pasted objects become the selection (the others deselected), names made unique
// (".001"). Returns how many (0: empty buffer, or an error in err).
int clipboard_objects_paste(Scene* s, const char* dir, char* err, size_t err_cap);
bool clipboard_objects_available(const char* dir);
void clipboard_objects_wait(void); // the file write in flight has finished (tests, quit)
void clipboard_free(void);         // every buffer (waits for the write)

// --- Shader Editor nodes (Blender's node.clipboard_copy / clipboard_paste) -----------------------------------------
// The selected nodes and the links between them. Returns how many nodes.
int clipboard_nodes_copy(const NodeTree* t);
// Adds them to t with their center at (x, y) (editor units: the mouse), the links between them restored; they become
// the selection (the active one the last). Returns how many (fewer when the tree is full).
int clipboard_nodes_paste(NodeTree* t, float x, float y);
bool clipboard_nodes_empty(void);

// --- AnimGraph nodes -------------------------------------------------------------------------------------------------
// The selected nodes (not the Output), their state machines and the links between them. The parameters they read go
// by name: pasting into another graph adds the missing ones. Returns how many nodes.
int clipboard_graph_copy(const AnimGraph* g);
int clipboard_graph_paste(AnimGraph* g, float x, float y);
bool clipboard_graph_empty(void);

// --- Material (Blender's Copy Material / Paste Material of the slot menu) ------------------------------------------
bool clipboard_material_copy(const Material* m);
// The copied node tree replaces m's (the name stays, as in Blender). m is a material of s: the node groups the tree
// uses go along (a group of s with the same name and content is used again). False when empty or without memory.
bool clipboard_material_paste(Scene* s, Material* m);
bool clipboard_material_empty(void);

// --- UVs (Blender's uv.copy / uv.paste) ------------------------------------------------------------------------------
// The UVs of the UV-selected visible faces (vis: uvedit_visible_faces), by connected island of faces. Returns how many
// faces.
uint32_t clipboard_uv_copy(const Mesh* m, const bool* vis);
// Every UV-selected island of visible faces with the same faces (count and sizes, in mesh order) as a copied island
// takes its UVs. Returns how many faces changed (0: nothing matched).
uint32_t clipboard_uv_paste(Mesh* m, const bool* vis);
bool clipboard_uv_empty(void);

// --- Property fields (ui_clip.c puts their values on the system clipboard as text) --------------------------------
// The numbers of a text such as "1.5", "45°", "1 m", "[1, 2, 3]" or "(0.8, 0.8, 0.8, 1.0)", up to cap. Returns how
// many.
int clipboard_parse_numbers(const char* text, double* out, int cap);
