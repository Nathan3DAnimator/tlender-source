// The material layers of an object (S4): the Burn modifier's burnt look (the Burnt node) and the Wet Layer modifier's
// wet film or wet material (the Wet Layer node) laid over every material of the object. A layered material is its
// own node tree with the layer nodes inserted between its surface and the Material Output (the wet material's nodes
// appended), compiled like any other: the render (CPU, GPU, Render X), the viewport's Rendered view and the real time
// engine (render.c) and the Material Preview (matpreview.c) show it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct Scene;
struct NodeTree;

// The object has a layer on (a Burn modifier with its layer, a Wet Layer modifier).
bool surface_layers_on(const struct Scene* s, int object);
// The tree of scene material `mat` (-1: the object's default surface, its color) with the object's layers over its
// surface, into *out (a NodeTree: large, the caller's). False when the object has no layer or the material has no
// surface.
bool surface_layers_tree(const struct Scene* s, int object, int mat, struct NodeTree* out);
// The layers' settings that change the look (the viewport renderer's scene hash; the Material Preview's key).
uint64_t surface_layers_hash(const struct Scene* s, int object);
