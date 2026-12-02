// The .tlend for the Rivora Engine (File > Export > Rivora Engine (.tlend)): the scene's .tlend plus what the Engine's importer
// cannot make by itself (RealEngine/notas-dev/importar-tlender.md, Q19):
//   - the evaluated mesh ("evalmeshes" before "end") of the objects with a modifier the Engine does not apply (Bevel,
//     Boolean, Remesh, Geometry Nodes, Shrinkwrap, Lattice, Surface / Mesh Deform, Wire, Spline Wrap, Cluster, Soft Mod,
//     Proximity Wrap, Screw; a Subdivision Surface over creased edges): the whole stack but the Armature, as the
//     viewport shows it;
//   - the nodes baked into images in UV space ("bake <output> <color space> <file>" after a node's lines, up to 4): the
//     ones that need the mesh (Ambient Occlusion, Bevel, Wireframe) and the Tlender's own surface materials (Water,
//     Fabric, Soil, Mud, Sand, Snow, Ice, Rock, Bark, Leaf, Lava...: TlShaderNode* with a shader output).
// A normal save writes neither (the bake takes seconds and makes files). notas-dev/tlend-q19-export.md has the details.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "io_formats.h"

struct Scene;
struct Mesh;
struct NodeTree;

#define TLEND_BAKE_MAX 4
#define TLEND_BAKE_PATH 260

// What a baked node's lines say: per image the node's output, its color space (0 sRGB, 1 Non-Color) and the file
// relative to the .tlend. A shader output (the surface materials) gets its PBR maps in this order, all on that output:
// base color (sRGB), roughness, normal (tangent space, OpenGL), then emission (sRGB) when it glows, else metallic when
// it has metal; each file ends in _basecolor, _roughness, _normal, _emission / _metallic. A Bevel's Normal is a tangent
// space normal map too (_normal).
typedef struct TlendBakeNode {
    const struct NodeTree* tree;
    int node;
    int count;
    int sock[TLEND_BAKE_MAX], colorspace[TLEND_BAKE_MAX];
    char file[TLEND_BAKE_MAX][TLEND_BAKE_PATH];
} TlendBakeNode;

typedef struct TlendEngineExtras {
    const struct Scene* scene;  // the live scene the file is written from (the evaluated meshes are its objects')
    struct Mesh** eval;         // per object: the evaluated mesh to write, NULL: none
    int eval_count;
    TlendBakeNode* bakes;
    int bake_count;
} TlendEngineExtras;

typedef struct TlendEngineOptions {
    bool evalmeshes, bakes;
    int resolution;             // the baked images' side (256..4096)
} TlendEngineOptions;
void tlend_engine_options_default(TlendEngineOptions* o);

// The object gets an evaluated mesh: a mesh object with a modifier on in the viewport that the Engine does not apply.
bool tlend_engine_wants_evalmesh(const struct Scene* s, int object);
// The node is baked (the kinds above, with an output that is linked).
bool tlend_engine_bakes_node(const struct NodeTree* t, int node);
// Evaluates the meshes and bakes the images next to tlend_path (in "<name>_assados/"). False with the reason in err.
bool tlend_engine_prepare(struct Scene* s, const char* tlend_path, const TlendEngineOptions* o, TlendEngineExtras* x,
                          IoReport* rep, char* err, size_t err_cap);
void tlend_engine_free(TlendEngineExtras* x);
// The bake lines of a node (NULL: none).
const TlendBakeNode* tlend_engine_bake_of(const TlendEngineExtras* x, const struct NodeTree* t, int node);

// The whole export: prepare, scene_save_file_engine, free.
bool tlend_engine_export(struct Scene* s, const char* path, const TlendEngineOptions* o, IoReport* rep, char* err,
                         size_t err_cap);

extern const IoFormat g_io_tlend_engine;
