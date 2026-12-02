// The Data API (plan item M1a): the properties of the scene's data read and written by a path of text, as Blender's
// data paths:
//   scene.frame_current                      objects["Cube"].location        objects["Cube"].location[2]
//   objects[0].name                          meshes[0].vertices[3].co        materials["Material"].name
//   actions["CubeAction"].cyclic             armatures[0].bones["Bone"].tail armatures[0].bones[1].roll
// A collection is indexed by a number or by a name in quotes. Five kinds of data: objects, meshes, materials, actions
// and armatures (with their bones), and the scene's own frame settings. Pure (no ImGui): scripts, the command line
// and the tests use the same two functions.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "scene.h"

typedef struct DataValue {
    char type;      // 'n' a number, 'b' true / false, 's' text, 'v' a vector of n numbers
    int n;          // 'v': how many (2 to 4)
    double num[4];  // 'n': num[0]; 'b': num[0] != 0; 'v': the components
    char text[160]; // 's'
} DataValue;

DataValue data_number(double v);
DataValue data_bool(bool v);
DataValue data_text(const char* s);
DataValue data_vec3(double x, double y, double z);
// "1.5", "true" / "false", "(1, 2, 3)" or "1 2 3", else text (quotes around it are dropped).
DataValue data_parse(const char* text);
void data_format(const DataValue* v, char* out, size_t cap);

// False (and why in err) when the path names nothing, the property can't be written or the value is of another kind.
bool data_get(const Scene* s, const char* path, DataValue* out, char* err, size_t err_cap);
bool data_set(Scene* s, const char* path, const DataValue* value, char* err, size_t err_cap);
// A batch of writes (MCP fase 1, F0.2: set_data with 1000 vertices did 1000 rebuilds). Between begin and end,
// data_set of a mesh's vertices[i].co only writes the position and marks the vertex (per mesh: a growable list of
// vertex indices, malloc'd inside data_api.c, freed by data_batch_end); data_batch_end refreshes each touched mesh once
// (mesh_update_positions_verts with its list: no mesh_rebuild, the topology stamp stays) and returns how many meshes it
// refreshed. Without a batch data_set keeps refreshing at once (scripts, the console). Not nested (a begin inside a
// batch is ignored); main thread only. A data_set that fails inside a batch writes nothing. Callers: t_set_data
// (mcp_tools.c) around its loop; run_python's host may wrap a script too (one refresh per mesh per script).
void data_batch_begin(Scene* s);
int data_batch_end(Scene* s);
// The scene's world color (scene.render.world_color / world_strength): written through world_set_color (world.h), so a
// scene with a World tree renders the new color too (F0.1; before, only RenderSettings.world_color changed and the
// render kept the tree's Background).

// The properties of a kind of data ("objects", "meshes", "materials", "actions", "armatures", "bones", "scene"), each
// as "name" or "name (read only)": for the completion of a console and for the tests. Returns how many.
int data_properties(const char* kind, const char** out, int cap);
