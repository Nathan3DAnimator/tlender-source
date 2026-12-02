// Named attributes of a mesh (Blender's generic attributes): float, 3- or 4-component values on the points (vertices),
// the corners (loops) or the faces. The simulations write theirs here and the materials read them by name (the
// Attribute and Color Attribute shader nodes). Mesh.attrs is NULL without any.
//
// Standard names (the simulations write them, the shaders and presets read them; use these so they meet):
//   "wetness"     float 0..1  how wet a surface is (terrain, mud, sand, cloth soaked by a liquid)
//   "foam"        float 0..1  foam / whitewater on a liquid surface
//   "velocity"    vector      speed of the surface or of the medium at the point (m/s, world space)
//   "age"         float       seconds since the element appeared (particles turned to mesh, liquid surface, debris)
//   "disturbance" float 0..1  how much a terrain / granular surface was dug, trampled or pushed
//   "depth"       float       depth of a liquid or of a footprint at the point (m)
//   "temperature" float       temperature (K) of a burning / cooling surface (lava, embers, metal)
//
// The topology functions of mesh.c keep them: a point attribute follows mesh_add_vert (zero), mesh_dup_vert (copy),
// mesh_vert_interp (interpolated) and the compaction of vertices; face and corner attributes follow added faces
// (zero) and removed faces. mesh_copy copies them; the undo snapshots keep them; the deformed copy of a mesh
// (Mesh.deformed) receives them (mesh_attrs_sync, scene_evaluate) when the topology is the same. An attribute whose
// count no longer matches its domain (an edit that does not know them) is stale: readers ignore it and
// mesh_attr_ensure makes it again (cleared). Writers call mesh_attr_changed after writing: the revision is a global
// serial, so readers comparing two meshes (the base one and its deformed copy) take the one written last.
// Saved in the .tlend (v48).
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct Mesh;

#define MESH_ATTR_NAME_LEN 64

// EDGE: the mesh's edges in Tlender's order (Mesh.edges, then the loose ones), as a .blend's edge attributes come in;
// the topology functions do not keep them (an edited mesh's edge attributes go stale).
typedef enum MeshAttrDomain { MESH_ATTR_POINT, MESH_ATTR_CORNER, MESH_ATTR_FACE, MESH_ATTR_EDGE } MeshAttrDomain;
// The data type a .blend attribute had (MeshAttr.btype: Blender 5's bke::AttrType + 1), kept to write it back; 0: a
// float attribute of Tlender's own. The values are floats here (ints exact up to 2^24, byte colors as linear rgba).
typedef enum MeshAttrBType {
    MATTR_B_NONE = 0, MATTR_B_BOOL, MATTR_B_INT8, MATTR_B_INT16_2D, MATTR_B_INT32, MATTR_B_INT32_2D, MATTR_B_FLOAT,
    MATTR_B_FLOAT2, MATTR_B_FLOAT3, MATTR_B_FLOAT4X4, MATTR_B_BYTE_COLOR, MATTR_B_COLOR, MATTR_B_QUAT
} MeshAttrBType;
// MeshAttr.flags (a .blend's): the default (render) and active color attributes, a UV map before the main one
// (Mesh.uv) in the file's list, the active UV map when it is not the main one
enum { MATTR_DEFAULT_COLOR = 1, MATTR_ACTIVE_COLOR = 2, MATTR_UV_BEFORE_MAIN = 4, MATTR_ACTIVE_UV = 8 };
// Blender's custom normals (the corner attribute "custom_normal", INT16_2D: each corner's two angles in its corner
// fan's space, BKE_lnor_space_custom_data_to_normal): the shading follows them (mesh.c, mesh_custom_normals_apply)
#define MESH_ATTR_CUSTOM_NORMAL "custom_normal"

typedef struct MeshAttr {
    char name[MESH_ATTR_NAME_LEN];
    uint8_t domain;    // MeshAttrDomain
    uint8_t comps;     // 1 (float), 2 (another UV map, on the corners: what USD and Alembic files carry), 3 (vector,
                       // color) or 4 (color with alpha)
    bool is_color;     // shown as a color attribute (Color Attribute node, the color attribute list)
    uint8_t btype;     // MeshAttrBType (a .blend's type), 0: Tlender's
    uint8_t flags;     // MATTR_DEFAULT_COLOR...
    float* data;       // count * comps
    uint32_t count, cap;
    uint64_t revision; // mesh_attr_changed
} MeshAttr;

typedef struct MeshAttrs {
    MeshAttr* items;
    int count, cap;
} MeshAttrs;

// The mesh's element count of a domain.
uint32_t mesh_attr_domain_count(const struct Mesh* m, int domain);
// The attribute of that name (NULL: none, or stale).
const MeshAttr* mesh_attr_find(const struct Mesh* m, const char* name);
// The first valid color attribute (the Color Attribute node with no name), NULL if none.
const MeshAttr* mesh_attr_first_color(const struct Mesh* m);
// The attribute made (or kept; resized and cleared when its domain, components or count changed) and its data to
// write (count * comps floats); NULL without memory or for a bad name / size.
float* mesh_attr_ensure(struct Mesh* m, const char* name, int domain, int comps, bool is_color);
// The same with the element count given (an edge attribute read before the mesh's edges are rebuilt)
float* mesh_attr_ensure_n(struct Mesh* m, const char* name, int domain, int comps, bool is_color, uint32_t count);
MeshAttr* mesh_attr_get(struct Mesh* m, const char* name); // valid or not, to set btype / flags; NULL: none
void mesh_attr_changed(struct Mesh* m, const char* name); // after writing an attribute's data
bool mesh_attr_remove(struct Mesh* m, const char* name);
// The color attribute becomes the active one (the first color: Vertex Paint paints it, a Color Attribute node with no
// name reads it). False when it is not a color attribute.
bool mesh_attr_set_active_color(struct Mesh* m, const char* name);
bool mesh_attr_rename(struct Mesh* m, const char* name, const char* new_name); // false: taken, empty or too long
void mesh_attrs_free(MeshAttrs* a);
MeshAttrs* mesh_attrs_copy(const MeshAttrs* a);
// The same attributes (names, domains, components, counts, revisions and data).
bool mesh_attrs_equal(const MeshAttrs* a, const MeshAttrs* b);

// The value of a valid attribute at corner `loop` of face `face` (vertex = loops[loop]), as rgba: 1 component -> (v, v,
// v, 1), 3 -> (x, y, z, 1). The domain picks the element.
void mesh_attr_corner_value(const struct Mesh* m, const MeshAttr* a, uint32_t face, uint32_t loop, float out[4]);
// Of the evaluated mesh (drawn, rendered) and its base mesh (same topology), the attribute written last; NULL if neither
// has it. owner: the mesh it is in.
const MeshAttr* mesh_attr_pick(const struct Mesh* eval, const struct Mesh* base, const char* name, const struct Mesh** owner);
// The deformed copy `dst` (same topology as `src`) gets src's attributes that src wrote after it (or that it lacks);
// the ones dst wrote last stay.
void mesh_attrs_sync(struct Mesh* dst, const struct Mesh* src);

// --- Hooks of the topology functions (mesh.c) ---
void mesh_attrs_vert_added(struct Mesh* m);                                  // after vert_count grew by one: zero
void mesh_attrs_vert_copy(struct Mesh* m, uint32_t dst, uint32_t src);       // mesh_dup_vert
void mesh_attrs_vert_interp(struct Mesh* m, uint32_t dst, const uint32_t* src, const float* w, int n);
void mesh_attrs_face_added(struct Mesh* m, uint32_t corners);                // after face_count / loop_count grew
// Vertices compacted: remap[old] = new or UINT32_MAX (old_count before, new_count after).
void mesh_attrs_remap_verts(struct Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count);
// Faces removed: fremap[old face] and lremap[old corner] = new or UINT32_MAX.
void mesh_attrs_remap_faces(struct Mesh* m, const uint32_t* fremap, uint32_t old_faces, const uint32_t* lremap, uint32_t old_loops);

// --- .tlend (fileio.c) ---
#include <stdio.h>
// "mattr N" then per attribute "ma <domain> <comps> <color> <count> <name>" and "md <values...>" (one line).
void mesh_attrs_write(FILE* f, const struct Mesh* m);
// After a "mattr N" line: reads the N attributes (read_line gives the next line; false on a bad file).
typedef bool (*MeshAttrReadLine)(void* user, char** line);
bool mesh_attrs_read(struct Mesh* m, int n, MeshAttrReadLine read_line, void* user);
