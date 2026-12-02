// MaterialX (plan items P6 and I35): a material as a MaterialX shading network, written and read as a .mtlx document
// and as UsdShade prims inside a USD file (io_usd_export.c / io_usd_import.c), without the MaterialX library.
//
// The network is a small graph (MtlxGraph): one surface shader node (Autodesk Standard Surface or OpenPBR Surface),
// the image nodes of its textures (with place2d for a UV transform, extract for one channel, convert for a float into a
// color, normalmap for the normal) and the surfacematerial. A Tlender material goes through its Principled BSDF: each
// socket maps to one input of the shading model (tables in mtlx.c, with the model's own defaults for the inputs a file
// leaves out), so Principled -> MaterialX -> Principled gives the same values back. Inputs MaterialX has no place for
// (the Principled's distribution, the subsurface method, nodes between the textures and the BSDF) are reported as
// approximated, like the other exporters do.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "io_common.h"

struct Scene;
struct Material;

typedef enum MtlxModel {
    MTLX_STANDARD_SURFACE = 0, // Autodesk Standard Surface (standard_surface), MaterialX's reference model
    MTLX_OPEN_PBR,             // OpenPBR Surface 1.1 (open_pbr_surface, I35): the exchange model of the plan
    MTLX_MODEL_COUNT
} MtlxModel;
const char* mtlx_model_name(MtlxModel m); // msgid ("Standard Surface", "OpenPBR")
bool mtlx_model_available(MtlxModel m);   // its table of inputs exists

#define MTLX_NAME_LEN 64
#define MTLX_MAX_INPUTS 48

typedef struct MtlxIn {
    char name[48];
    char type[24];          // MaterialX type: float, color3, color4, vector2, vector3, filename, string, integer, boolean
    float v[4];             // the value (numbers)
    int nv;                 // how many numbers (0: none or a string)
    char str[TL_IMAGE_PATH_LEN]; // filename / string value
    char colorspace[32];    // a filename's colorspace ("srgb_texture", "lin_rec709"; "" = raw / the document's)
    int node;               // the node it is connected to (-1: a value)
    char output[24];        // that node's output ("" = its only one)
} MtlxIn;

typedef struct MtlxNode {
    char cat[40];           // category: standard_surface, open_pbr_surface, image, place2d, extract, convert, normalmap...
    char name[MTLX_NAME_LEN];
    char type[24];          // output type (surfaceshader, color3, float, vector3...)
    MtlxIn in[MTLX_MAX_INPUTS];
    int nin;
} MtlxNode;

typedef struct MtlxGraph {
    char name[MTLX_NAME_LEN]; // the material's name (the surfacematerial)
    MtlxNode* nodes;
    int n, cap;
    int surface;            // the surface shader node, -1
} MtlxGraph;

void mtlx_graph_init(MtlxGraph* g);
void mtlx_graph_free(MtlxGraph* g);
int mtlx_add_node(MtlxGraph* g, const char* cat, const char* name, const char* type); // -1 without memory
MtlxIn* mtlx_set_input(MtlxNode* n, const char* name, const char* type);             // the existing one or a new one
const MtlxIn* mtlx_input(const MtlxNode* n, const char* name);
int mtlx_find_node(const MtlxGraph* g, const char* name);
// A shading model from a node category ("standard_surface", "open_pbr_surface"), -1 for others.
int mtlx_model_of(const char* cat);

// A material's network in `model`. texture_path maps an image file to what the document names (NULL: as is). Returns
// false without memory; *approximated tells that the material had more than the model can say.
bool mtlx_graph_from_material(const struct Material* m, MtlxModel model, MtlxGraph* g, bool* approximated);
// A new material of s from the network (its surface shader's values and textures on a Principled BSDF). Image paths
// relative to base_dir are made absolute. Returns the material's index, -1 when the graph has no known surface shader
// (unknown_shader names it) or without memory.
int mtlx_material_from_graph(struct Scene* s, const MtlxGraph* g, const char* base_dir, char* unknown_shader, size_t cap);

// The values the network gives each Principled BSDF socket (by its name), for the tests and the USD layers: false when
// the socket has no input in the model.
bool mtlx_principled_value(const MtlxGraph* g, const char* socket, float out[4]);

// --- .mtlx documents ------------------------------------------------------------------------------------------------
// Writes the materials' networks into one document (MaterialX 1.39, colorspace lin_rec709); image paths relative to the
// document's folder when they are under it. False with err.
bool mtlx_write_file(const char* path, const MtlxGraph* graphs, int count, char* err, size_t err_cap);
// Reads every surfacematerial of a document (nodes at the top level or inside nodegraphs; nodedef / looks ignored).
// *graphs is malloc'd (mtlx_graphs_free). False with err when the file is not MaterialX.
bool mtlx_read_file(const char* path, MtlxGraph** graphs, int* count, char* err, size_t err_cap);
bool mtlx_read_text(const char* text, size_t len, MtlxGraph** graphs, int* count, char* err, size_t err_cap);
void mtlx_graphs_free(MtlxGraph* graphs, int count);

// Exports scene material mi to a .mtlx / imports every material of a .mtlx into the scene (the first index in *first,
// how many in the return; -1 on error).
bool mtlx_export_material(const struct Scene* s, int mi, MtlxModel model, const char* path, bool* approximated, char* err,
                          size_t err_cap);
int mtlx_import_file(struct Scene* s, const char* path, int* first, char* err, size_t err_cap);
