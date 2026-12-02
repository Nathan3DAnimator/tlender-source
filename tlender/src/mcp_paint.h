// The texturing core of the MCP tools (MCP fase 2, F9; notas-dev/mcp-modelagem-auditoria.md "Fase 2: contratos"):
// paint by UV circles or by 3D spheres on a texture set's layer, a decal (an image sent inline or a text rasterized here)
// projected on the surface, and the reading of a set's composite. mcp_paint.c (pure part: tested directly) and
// mcp_tools_paint.c (texture_create, texture_layer, get_texture, paint, decal, bake_maps). Main thread; no GPU.
//
// Where the images live (no path, rule 5 of mcp_tool_util.h): a texturing project (texpaint.h) of the mesh object. Its
// painted texels are TexPlanes in Scene.tex: in memory, saved inside the .tlend with the project (texio.c) and kept by
// the undo (texpaint_data_copy shares the blocks, copy on write: texplane_block_write copies a shared block before the
// first write). The material sees them through the "texset:<project>:<set>:<channel>" keys (texpaint_bind_material),
// so render_view, render_image, F12 and the exporters show the paint. The Image Editor's generated images keep no
// pixels of their own (only their parameters) and are not used here.
//
// After a write the tool calls texlayer_touch + texset_touch and texpaint_images_stale; render_view and get_texture call
// texpaint_images_refresh before reading (the CPU composite). The planes are only CPU data: TexBlock.gen goes up with
// each write and the Texture Paint mode's GPU mirror follows it when that mode opens (TEXBLOCK_GPU_NEWER is never set
// by anyone today; a block with it would be refused: "leave Texture Paint first").
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"
#include "mcp.h"
#include "texgeom.h"
#include "texpaint.h"

// --- Limits (per call) ----------------------------------------------------------------------------------------------
#define MCP_TEX_MAX_RES 4096              // texture_create / bake_maps resolution (TEX_MAX_RES is the program's 8192)
#define MCP_PAINT_MAX_POINTS 20000u       // dabs of one paint call
#define MCP_DECAL_MAX_PIXELS (2048 * 2048) // an inline image or a rasterized text
#define MCP_DECAL_MAX_PNG (8u << 20)      // bytes of the decoded PNG of "png_base64"
#define MCP_TEXT_MAX_BYTES 512            // UTF-8 of a decal's text (lines split at '\n')
#define MCP_TEXT_MAX_HEIGHT 1024          // px of one line of rasterized text
#define MCP_BAKE_MAX_AO_RAYS 256
#define MCP_TEX_PREVIEW_MAX 1024          // get_texture / bake_maps picture: longer side

_Static_assert(MCP_TEX_MAX_RES <= TEX_MAX_RES, "the MCP's resolutions are ones the program takes");
_Static_assert(MCP_DECAL_MAX_PIXELS <= 16384 * 16384, "decal sizes fit in int");

// --- What a dab writes ------------------------------------------------------------------------------------------------
// Channels by TexChannelDef.id ("basecolor", "roughness", "metallic", "height", "emissive", ...) with their values in the
// space TexBrushChannel stores (color channels sRGB 0..1, what a color picker shows; the others 0..1, height -1..1). A
// channel the set does not have enabled is refused ("the set has no \"emissive\" channel: texture_create channels").
typedef struct McpPaintValues {
    uint32_t ch_mask;          // bit per TexChannel
    float v[TCH_COUNT][3];
} McpPaintValues;

typedef struct McpPaintBrush {
    float radius;              // UV units (paint "uv") or mesh units (paint "surface")
    float hardness;            // 0 soft .. 1 hard (where the falloff starts)
    float opacity;             // the most this call reaches on a texel (overlapping dabs never build past it)
    bool backface;             // surface: also texels whose normal faces away from the dab's normal (default false)
} McpPaintBrush;

typedef struct McpPaintReport {
    uint32_t texels;           // texels written (any channel)
    uint32_t blocks;           // TEX_BLOCK x TEX_BLOCK blocks touched
    uint32_t missed;           // surface dabs that met no texel (off the set's faces, or a face without UV room)
} McpPaintReport;

// One call = one stroke, with the texel math of texstroke's Paint tool (texbrush.c: the value over the plane as it was
// before the call, by the stroke opacity reached at that texel, coverage likewise), so a stroke by the MCP and one by the
// person look the same. Per texel the call's opacity is the largest of opacity x falloff over the dabs. Targets: the
// paint planes of layer l of set t (texlayer_paint_plane, made when missing; mask = the layer's mask plane, only
// v[0][0] is used). Before writing each function takes texplane_copy of every target (shared blocks: cheap) and, on a
// failure midway (no memory), puts them back and returns -1 (nothing changed); on success it frees the copies.
//
// uv: dab centers uv[2*i] (u, v in the 0..1 square of tile 1001; UDIM sets are refused by texture_create) with radius in
// UV units; every texel whose center is in a circle is painted (also outside the islands: harmless, and the dilation
// keeps the seams clean).
int mcp_paint_uv(TexSet* t, TexLayer* l, bool mask, const float* uv, uint32_t n, const McpPaintBrush* b,
                 const McpPaintValues* v, McpPaintReport* rep);
// surface: dab centers pts[i] (mesh space, on the surface: the tool snaps them with mesh_ray_hit / the nearest point
// first) with normals nrm[i] (NULL: no facing test) and radius in mesh units; the texels whose surface point
// (texposmap_point) is within the sphere, facing it unless backface. pm: the set's position map (the tool builds it per
// call with texposmap_build(m, t->slot, t->width, t->height, t->tiles, t->tile_count, 2) and frees it).
int mcp_paint_surface(TexSet* t, TexLayer* l, bool mask, const TexPosMap* pm, const vec3* pts, const vec3* nrm,
                      uint32_t n, const McpPaintBrush* b, const McpPaintValues* v, McpPaintReport* rep);

// --- Decals ---------------------------------------------------------------------------------------------------------
// An image projected along -normal onto the texels whose surface point is inside the box (|x| <= width/2, |y| <=
// height/2 on the decal's plane, |z| <= depth) and whose normal faces it (dot >= min_facing): the image's color goes
// into "basecolor" (when v->ch_mask has it, the image replaces v's color) and its alpha x opacity is the coverage; the
// other channels in v take their values under the same alpha (a sticker's roughness...). Bilinear sampling.
typedef struct McpRaster {
    uint8_t* rgba;             // straight alpha, top row first; malloc'd, freed by mcp_raster_free
    int w, h;
} McpRaster;
void mcp_raster_free(McpRaster* r);

typedef struct McpDecal {
    const McpRaster* img;      // the caller's
    vec3 center;               // mesh space, on or near the surface
    vec3 normal;               // unit, out of the surface (the tool takes the surface normal at center when not given)
    vec3 up;                   // the image's top, made perpendicular to normal (default: the mesh's +Z, or +Y when
                               // parallel)
    float width, height;       // mesh units (one given: the other from the image's aspect)
    float depth;               // half thickness of the box (default 0.25 x min(width, height))
    float min_facing;          // default 0.2
    bool mirror_x;             // false
} McpDecal;
int mcp_paint_decal(TexSet* t, TexLayer* l, const TexPosMap* pm, const McpDecal* d, float opacity,
                    const McpPaintValues* v, McpPaintReport* rep);

// "png_base64": a PNG sent inline (gltf_base64_decode, io_gltf_internal.h, then png_decode_rgba), at most
// MCP_DECAL_MAX_PNG bytes decoded and MCP_DECAL_MAX_PIXELS pixels. Never a path (a string that is no base64 PNG is
// refused: "png_base64 is not a PNG (it starts with ...): send the file's bytes as base64"). False after mcp_fail.
bool mcp_arg_png(McpCall* c, const char* key, McpRaster* out);
// A text as an image without any file: text3d_set on a temporary Curve (curve_reset ... curve_free; never in the scene)
// with text3d_default_font() (the system's font: no path from the AI), each spline by spline_eval_points, filled
// non-zero at 4x4 samples per pixel; one line per '\n', height_px per line, pad pixels around, color over bg (bg alpha 0:
// transparent). False with err: empty text, too big, or no font on this system ("no system font: send the inscription as
// png_base64").
bool mcp_text_raster(const char* utf8, int height_px, const float color[4], const float bg[4], int pad, McpRaster* out,
                     char* err, size_t err_cap);

// --- Reading a set ----------------------------------------------------------------------------------------------------
// Mean, minimum and maximum of a channel's composite (texpaint_image_provider of its key: RGBA8, the caller frees) over
// the texels the position map covers (the islands), and the covered fraction: what get_texture and bake_maps answer
// beside the picture, so the AI checks a paint or a bake by numbers too.
typedef struct McpTexStats {
    float mean[4], min[4], max[4];
    float covered;             // fraction of the texels on the set's faces
} McpTexStats;
void mcp_tex_stats(const uint8_t* rgba, int w, int h, const TexPosMap* pm, McpTexStats* out);
