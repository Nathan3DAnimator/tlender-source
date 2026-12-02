// Texture transfer between UV layouts (plan item I34, in the manner of Mari's transfer): an image painted for one UV
// map remade for another one of the same mesh. Each texel of the destination layout is found on its triangle there,
// the same surface point is looked up in the source layout and the source is sampled there (bilinear). Before that the
// source is spread past its own islands (the nearest covered texel's value, jump flooding), so a sample next to a
// source seam never reads the empty texels between the islands; after it the result is spread past the destination's
// islands the same way (mipmaps and filtering read across them). That is what keeps the seams of either layout from
// showing.
//
// Images are floats, `comps` per texel, row 0 the bottom (v = 0), like the Tlender's (TexImage, the paint planes).
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct Mesh;
struct Scene;
struct TexProject;

// Which texels of a w x h image a UV layout covers (the faces of material slot `slot`, -1 all): cov[i] = 1 inside.
// uv: per loop (the mesh's own map or a corner attribute), in the 0..1 square.
void textransfer_coverage(const struct Mesh* m, const float (*uv)[2], int slot, int w, int h, uint8_t* cov);

// The image `src` (sw x sh, layout uv_src) remade in the layout uv_dst as dst (dw x dh). padding: texels spread past
// the destination's islands (-1 everywhere, 0 none). False without memory.
bool textransfer_image(const struct Mesh* m, int slot, const float (*uv_src)[2], const float (*uv_dst)[2], const float* src,
                       int sw, int sh, int comps, float* dst, int dw, int dh, int padding);

// The UV maps of a mesh: its own map and the corner attributes of two components (M6c's other UV maps).
int textransfer_uv_maps(const struct Mesh* m, char (*names)[64], int cap); // names; the first is the mesh's own
// Transfers every painted texel of the object's texture project (every paint layer and painted mask of every set) from
// the mesh's UV map to the corner attribute `uv_name`, then makes that layout the mesh's UV map (the old one goes into
// the attribute, so doing it again goes back). Fills, generators and filters follow the new layout on their own. The
// baked mesh maps are dropped (they belong to the old layout: bake again, or Auto Rebake does). UDIM sets are not
// supported (false with the reason). planes: how many paint planes were moved.
bool textransfer_project(struct Scene* s, int object, struct TexProject* p, const char* uv_name, int* planes, char* err, int cap);
