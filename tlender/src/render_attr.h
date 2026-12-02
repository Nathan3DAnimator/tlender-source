// Mesh attributes in the render (the Attribute and Color Attribute nodes by name: mesh_attr.h, or a vertex group).
// While the materials compile, each attribute name a node reads gets an id (svm_set_attribute_resolver); the triangles
// then copy their three corners' values (rgba) of every id into a block per id, all triangles of the scene in order
// (zeros where the object has no such attribute, as Cycles' missing attribute). Layout in kfloats at KD_ATTR_OFFSET:
// [count, base of id 0, base of id 1...] then the blocks (12 floats per triangle; base -1: no object has it).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

struct Scene;
struct Object;
struct Mesh;
struct MeshAttr;

#define RENDER_MAX_ATTRS 32
// Reserved name: the Geometry node's Pointiness, computed from the mesh rendered (mesh_pointiness.h) only when a
// material reads it.
#define RENDER_ATTR_POINTINESS "tl_pointiness"

typedef struct RenderAttrs {
    int n;
    char names[RENDER_MAX_ATTRS][64];
    bool color[RENDER_MAX_ATTRS]; // Color Attribute node: "" is the mesh's first color attribute
    float* data[RENDER_MAX_ATTRS]; // room * 12, NULL until an object has it
    size_t room;
    // the current object's sources of each id
    const struct Mesh* src_mesh[RENDER_MAX_ATTRS];
    const struct MeshAttr* src_attr[RENDER_MAX_ATTRS];
    int src_group[RENDER_MAX_ATTRS]; // vertex group index, -1
    const struct Mesh* src_rain[RENDER_MAX_ATTRS]; // "tl_rain": a moving object under the rain (rain_obj.h)
    bool src_point[RENDER_MAX_ATTRS];              // RENDER_ATTR_POINTINESS: the values are in scratch
    float* scratch; // owned: the Pointiness per vertex of scratch_mesh (render_attrs_free)
    size_t scratch_cap;
    // what scratch holds, so the instances of one mesh compute it once
    const struct Mesh* scratch_mesh;
    const void* scratch_co;
    uint32_t scratch_key[4]; // vertices, topology stamp, revision, deformation serial
} RenderAttrs;

// Starts collecting names (and makes the compiler ask for them) for a render of up to `room` triangles.
void render_attrs_begin(RenderAttrs* ra, size_t room);
void render_attrs_end_compile(RenderAttrs* ra); // the compiler no longer resolves names
// The attributes of an object's mesh (eval: the mesh rendered; base: its own, same topology).
void render_attrs_object(RenderAttrs* ra, const struct Mesh* eval, const struct Mesh* base);
void render_attrs_no_object(RenderAttrs* ra); // triangles that are not a mesh's (hair, spheres): zeros
// Triangle ti of face `face` with those loops as corners.
void render_attrs_triangle(RenderAttrs* ra, uint32_t ti, uint32_t face, const uint32_t corner[3]);
// kfloats needed for ntris triangles, and writing them at `off`.
uint32_t render_attrs_floats(const RenderAttrs* ra, uint32_t ntris);
void render_attrs_write(const RenderAttrs* ra, float* kfloats, uint32_t off, uint32_t ntris);
void render_attrs_free(RenderAttrs* ra);
