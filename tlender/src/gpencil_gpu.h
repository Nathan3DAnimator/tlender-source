// Grease Pencil in the viewport (renderer_gpencil.c; plan F7, notas-dev/grease-pencil.md). One pipeline draws strokes
// and fills from one storage buffer per object: the vertex shader expands each stroke into a ribbon (2 vertices per
// point, miter joins limited to a bevel, round or flat caps pushed out at the ends, 1-point strokes as dots) and passes
// fill vertices through. The CPU raster of the F12 (gpencil_render.h) runs the same math (gp_expand_vertex), so both
// match (test gpencil-paridade).
//
// Order (Blender's 2D Layers): objects back to front by their origin's depth; inside an object, layers bottom to top and,
// in each layer, stroke by stroke its fill then its line: per (layer, shown keyframe or ghost) one push and one indexed
// draw per block of the drawing, in block order (Onda 1). Depth tested against the scene (LESS_OR_EQUAL), no depth writes, straight-alpha
// blending (src SRC_ALPHA / ONE_MINUS_SRC_ALPHA, alpha ONE / ONE_MINUS_SRC_ALPHA). Onion ghosts first (under the shown
// drawing), never in the F12 nor the playblast.
//
// Shaders: shaders/gpencil.vert, shaders/gpencil.frag (PC and Android shader lists). No vertex input; set 0 binding 0
// the points (STORAGE_BUFFER, vertex stage, readonly); push constants GpPush (VERTEX | FRAGMENT, 0..128).
//
// Memory and lifetime (Onda 1: per BLOCK, not per object; the shaders and GpPush do not change):
// - GpView: made by gp_view_create (renderer_init), destroyed by gp_view_destroy (renderer_shutdown, after
//   vkDeviceWaitIdle: every chunk, set and pool destroyed at once). Owns its pipeline, layout, set layout, descriptor
//   pools (FREE_DESCRIPTOR_SET_BIT, grown by new pools), the chunks, the block entries, the object draw lists and the
//   live stroke's ring.
// - Chunk: one device-local VkBuffer (STORAGE | INDEX | TRANSFER_DST) of GP_GPU_CHUNK_BYTES (or less: maxStorageBufferRange
//   and max_points * 48, rounded down to 48), one vkAllocateMemory (gpu_buffer_create_device), and ONE descriptor set
//   binding the whole chunk (written once at creation, never updated after). A block bigger than a chunk gets a chunk of
//   its own sized to it; past the limits it is not drawn (logged once): the limit is per block, no longer per object.
// - Block entry (key: GpBlock.revision + gp_object_style_key of the object; Alt+D objects with the same styles share
//   it): one sub-allocation of a chunk [offset, offset + size), offset and size multiples of 48: the block's GpGpuPoints
//   (gp_build_block with point_base = offset / 48), then its uint32 indices at offset + points * 48 (first_index =
//   that / 4). Uploaded once with rnd_upload_data(chunk, offset, ...). Never written again: a changed block is a new
//   revision, a new entry. Freed when (a) unused for GP_GPU_IDLE_FRAMES frames, or (b) the resident bytes pass
//   GP_GPU_BUDGET_BYTES, least recently used first; an entry used by this frame's draw lists is never freed. A freed
//   range goes to GpView's deferred list {chunk, offset, size, VkCtx.frame_number} and back to the chunk's free list
//   (first fit, neighbors merged) once frame_number >= its frame + TL_FRAMES_IN_FLIGHT. An empty chunk beyond the first
//   goes through rnd_defer_destroy and its set into the garbage list {set, frame_number} (vkFreeDescriptorSets after
//   TL_FRAMES_IN_FLIGHT frames), as before.
// - Object draw list (keyed by GpData.uid; plain malloc'd memory, no GPU handle): for gp_build_key, the ranges (layer,
//   shown / ghost side and the ghost's alpha) and per range its block entries in draw order. Remade only when the key
//   changes, by lookups: only the blocks without an entry are built and uploaded. The new list is made complete BEFORE
//   the old one is dropped (without memory or a failed upload the old list keeps drawing and the next frame retries).
//   Uids gone (delete, undo, new file) drop their list; their entries age out by (a)/(b).
// - Effect: a new stroke uploads its block only; a layer's opacity / tint drag uploads nothing (read from GpData at draw);
//   the play's keys and the onion ghosts already seen upload nothing; a ghost draws from the same entries as its key.
// - The live stroke: one host-visible, coherent buffer per frame in flight (points then indices), written by the CPU
//   in gp_view_prepare for slot VkCtx.frame (its fence was waited by vkctx_begin_frame: the GPU no longer reads it), its
//   own descriptor set per slot. Grown by making a new buffer (the old one destroyed: this slot's frame is over). The
//   slot's set is written only after the new buffer exists; when creating it fails, the slot keeps no buffer, its set
//   goes to the garbage list and set = VK_NULL_HANDLE (no set ever names a destroyed buffer).
//
// Synchronization the caller keeps: gp_view_prepare runs inside renderer_prepare, before the render pass, and records
// its uploads with rnd_upload_data; renderer_prepare's barrier after the copies covers TRANSFER_WRITE -> SHADER_READ at
// VERTEX_SHADER (storage buffer) and INDEX_READ at VERTEX_INPUT (renderer.c's upload_flush has both). A chunk range is
// written only while no frame in flight can read it (fresh, or freed TL_FRAMES_IN_FLIGHT frames ago: those frames'
// fences were waited), so a reused range needs no write-after-read barrier; copies into one range while frames in
// flight read OTHER ranges of the same chunk are disjoint memory (no hazard). gp_view_draw only records draws in the
// active pass. Everything runs on the main thread.
//
// Limits: index values are chunk-global: 4 * (offset / 48 + local) + corner < 4 * max_points <= maxDrawIndexedIndexValue
// (2^24 - 1 at least without fullDrawIndexUint32) and a chunk binding <= maxStorageBufferRange (128 MiB at least).
// pushConstants: 128 bytes (Vulkan's guaranteed minimum), GpPush as before (pushed once per range; binding another
// chunk's set with the same layout keeps them).
//
// ===== Onda 2 (item 2, quality: notas-dev/grease-pencil.md "Onda 2: contratos"). Each block below names its slice; until
// that slice lands the code is the Onda 1 one described above. =====
//
// Slice D, joins: an index v names point v >> 2 and CORNER v & 3 (was: v >> 1 and side v & 1): 0 left-in, 1 right-in,
// 2 left-out, 3 right-out. A point's "in" pair faces the previous point (or the start cap / the dot's back), its "out"
// pair the next one (or the end cap / the dot's front). Same width math as before (perpendicular to the segment and to
// the eye ray, min_px), hw = the half width there:
// - interior point: n_in, n_out the two segments' normals, m = normalize(n_in + n_out), L = 1 / max(dot(m, n_in), 1e-4).
//   L <= GP_GPU_MITER_LIMIT: the four corners at p -/+ m * L * hw (in == out: the join quad has no area; the segments meet
//   at the miter, as before). L > GP_GPU_MITER_LIMIT, a BEVEL: on the outer side (the one the turn opens: the sign of
//   cross(t_in, t_out) in screen space) in = p + n_in * hw, out = p + n_out * hw; on the inner side in = out = the inner
//   miter p - m * L * hw * k, k = min(1, min(|seg_in|, |seg_out|) / (hw * sqrt(L * L - 1))) (screen lengths: the inner
//   corner never passes the neighbor points). across -1 on the left corners, +1 on the right, along 0 (times the
//   antialiasing margin, as everywhere). Because the bevel triangle's across runs from the far inner corner, the two
//   OUTER corners also slide along their own segment's screen direction (in forward, out back; across unchanged, so the
//   segments' sides stay straight) by what puts the coverage's edge on the true bevel's chord, at most 2 margins
//   (2 * (grow - 1) * radius): without it the edge fell ~1.6 px inside the chord and thinned the turn.
// - open ends: the start's out pair at p -/+ n_out * hw and its in pair the same pushed back by t_out * hw with along -1
//   (round cap; a flat cap pushes as Onda 1 did); the end mirrored (out pair pushed forward, along +1). A closed stroke
//   has no ends: its first and last points are interior points through `other`.
// - a 1-point stroke is ONE point now (no copy): in pair pushed back and out pair pushed forward along the view's x axis.
// - fill vertices: corner 0 only (v = 4a; corners 1..3 unused).
// Triangles: segment i -> j (j = i + 1, or the closing last -> first): (4i+2, 4i+3, 4j+0), (4i+3, 4j+1, 4j+0); at EVERY
// point the join / cap quad (4p+0, 4p+1, 4p+2), (4p+1, 4p+3, 4p+2) (no area unless a bevel or a cap: the rasterizer drops
// it); a fill triangle (a, b, c) is (4a, 4b, 4c). 12 indices per point (was 6, plus the repeated ends of Onda 1, which
// go). gp_expand_vertex, gpencil.vert, gp_build_block (with point_base: v = 4 * (point_base + local) + corner) and the F12
// raster (gpencil_render.c reads the point as index >> 2) change together. Limits: 4 * points + 3 <=
// maxDrawIndexedIndexValue (2^24 - 1 at least: 4 194 303 points in a chunk; a 16 MiB chunk holds 349 525).
//
// Slice C, translucency without darkening (the F12's per-stroke max, gpencil_render.h) and its blending in linear: the
// viewport draws its Grease Pencil into a LAYER TARGET per view (one render pass before the main pass), then lays it over
// the scene in the main pass (the composite), instead of blending each triangle into the window.
// - Layer target (per area slot 0 .. RENDERER_VIEW_SLOTS - 1, owned by GpView): color R8G8B8A8_SRGB (COLOR_ATTACHMENT |
//   SAMPLED, and TRANSFER_SRC like z, for gp_view_layer_read: premultiplied linear, the hardware blends in linear and stores sRGB), z R32_SFLOAT (COLOR_ATTACHMENT |
//   SAMPLED: the window NDC depth of the last fragment written), depth D16_UNORM (not ctx->depth_format: see the bands
//   below) (DEPTH_STENCIL_ATTACHMENT |
//   TRANSIENT_ATTACHMENT, memory LAZILY_ALLOCATED when the device has such a type: nothing on a tiler; else device
//   local), their views, one VkFramebuffer, one composite descriptor set (binding 0 color, 1 z: COMBINED_IMAGE_SAMPLER,
//   nearest, texelFetch; written once at creation, never updated). Sized to the view in framebuffer pixels. Made on
//   the first gp_view_prepass of the slot with something to draw; a new size makes a new target (the old handles go to
//   GpView's deferred list {images, views, memory, framebuffer, set, VkCtx.frame_number}, destroyed TL_FRAMES_IN_FLIGHT
//   frames later); a slot with no Grease Pencil for GP_GPU_IDLE_FRAMES frames frees its target the same way, and at
//   once when gp_view_prepare finds no Grease Pencil at all (no shown object, no live stroke: deleted, new file) or the
//   slot had no gp_view_prepass in the frame before (its view closed);
//   gp_view_destroy frees all (after vkDeviceWaitIdle). Memory: 8 bytes per pixel (+ the depth where not lazy), in
//   gp_view_layer_memory; no other budget.
// - Its render pass (GpView's, made in gp_view_create; 1 sample): 0 color CLEAR (0) / STORE, UNDEFINED ->
//   SHADER_READ_ONLY_OPTIMAL; 1 z CLEAR (1.0) / STORE, the same layouts; 2 depth CLEAR (1.0) / DONT_CARE (stencil
//   DONT_CARE), UNDEFINED -> DEPTH_STENCIL_ATTACHMENT_OPTIMAL. renderArea: the screen box of what the slot draws (block
//   boxes projected, clamped to the target; the composite reads only inside it). Dependencies: EXTERNAL -> 0 with
//   src FRAGMENT_SHADER | COLOR_ATTACHMENT_OUTPUT | LATE_FRAGMENT_TESTS (the previous frame's composite reads: a
//   write-after-read; and the depth's last writes) srcAccess DEPTH_STENCIL_ATTACHMENT_WRITE, dst COLOR_ATTACHMENT_OUTPUT
//   | EARLY_FRAGMENT_TESTS | LATE_FRAGMENT_TESTS dstAccess COLOR_ATTACHMENT_WRITE | DEPTH_STENCIL_ATTACHMENT_READ |
//   DEPTH_STENCIL_ATTACHMENT_WRITE; 0 -> EXTERNAL with src COLOR_ATTACHMENT_OUTPUT / COLOR_ATTACHMENT_WRITE, dst
//   FRAGMENT_SHADER / SHADER_READ (the main pass's composite, later in the same command buffer). The block and live
//   uploads keep renderer_prepare's barrier (it is before every prepass: VERTEX_SHADER storage reads and INDEX_READ).
//   One target per slot is enough: the frames in flight run in submission order on one queue and the EXTERNAL -> 0
//   dependency orders this frame's writes after the earlier composite's reads.
// - Skip: a slot whose key (view matrices and size, the drawn objects' draw-list keys, their layers' opacity / tint and
//   onion colors, the live stroke's serial, onion on / off) equals the last one records NO pass: its images stay in
//   SHADER_READ_ONLY_OPTIMAL with last frame's content and the composite reads them (a still screen costs one composite).
// - The strokes in the layer pass: the pipeline of the layer pass (same layout, set and shaders: GPPUSH_LAYER) with depth
//   test LESS and depth writes against the target's own depth, never the scene's. Each stroke drawn gets an ordinal n
//   (counted in draw order over the whole slot: ghosts, layers, objects, the live stroke) and three depth levels, so a
//   later stroke always passes over an earlier one and a stroke passes over itself only once per level:
//     z = 1 - band * (3 * n + level), level 1 = its fill, 2 = its line's edge fragments, 3 = its line's interior
//   (coverage >= GP_GPU_INTERIOR). n = GpPush.pad0 (stroke_base: the strokes drawn before this draw) + the block-local
//   stroke index in GpGpuPoint.flags >> GPGPU_STROKE_SHIFT; band = GpPush.pad1[0] (gp_layer_band(depth format)). The
//   vertex shader writes gl_Position.z = z * gl_Position.w (no gl_FragDepth: early depth stays on) and passes the TRUE
//   window depth (clip.z / clip.w of mvp, noperspective) for the z target. Every block is drawn TWICE in a row: first
//   GPPUSH_LAYER (fills and interiors: line fragments with coverage < GP_GPU_INTERIOR discarded), then GPPUSH_LAYER |
//   GPPUSH_EDGES (edges: fragments with coverage >= GP_GPU_INTERIOR and fill fragments discarded). Result per stroke: an
//   interior pixel is blended once at its full coverage (= the F12's max), an edge pixel once with the first edge
//   fragment's coverage (<= the max), never above the stroke's alpha; the only loss against the F12 is a 1-pixel fringe of
//   a stroke under a LATER translucent stroke's interior of the same block (the fringe draw comes after it). When
//   (3 * n + 3) * band would reach 1 the slot clears its depth (vkCmdClearAttachments, the box) and n starts over (D16:
//   every 10 921 strokes). band: 2 steps of the format (D16: 2 / 65535). The layer's depth is ALWAYS D16 (changed in
//   slice C): the shader writes z * w, and (z * w) / w and the interpolation are only exact to about a float's step, which
//   in D32_SFLOAT let a stroke blend twice over itself in perspective (the "8" at alpha 0.5 gave 0.87). In D16, with z a
//   quarter step above its code, those errors never leave the code.
//   Fragment outputs: 0 = (rgb * a, a), linear premultiplied (blend ONE / ONE_MINUS_SRC_ALPHA on color and alpha,
//   the F12's src-over), 1 = the true depth (no blending: needs the device's independentBlend, enabled by vkctx.c when
//   supported).
// - The composite (main pass, the pipeline of the composite: vkctx_samples_for(rp), depth test LESS_OR_EQUAL against the
//   scene, no depth writes, blend as the Onda 1 pipeline: SRC_ALPHA / ONE_MINUS_SRC_ALPHA, alpha ONE / ONE_MINUS_SRC_ALPHA;
//   shaders/gpencil_composite.vert/.frag, a full-view triangle clipped by the view's scissor, GpCompositePush): reads the
//   two targets at gl_FragCoord.xy - origin, discards a <= 1/1024, writes gl_FragDepth = z and (srgb(rgb / a), a). So the
//   strokes blend among themselves in linear like the F12, and one pixel is tested against the scene once, with the
//   depth of the LAST stroke drawn there (a pixel where an earlier stroke is hidden by a mesh and a later one is not shows
//   both: documented, rare in 2D Layers). The over onto the scene stays in display space, like every other translucent
//   thing in the viewport (the window is UNORM): parity with the F12 there is slice E's.
// - Fallback (the Onda 1 direct path, gp_view_draw, unchanged): no independentBlend, the target or its pipelines could not
//   be made, or the view had no prepass this frame (the playblast's slot included until it has one). Logged once.
#define GP_GPU_MITER_LIMIT 1.5f    // slice D: miter length / half width above which a join is beveled (a turn of ~96 deg)
#define GP_GPU_INTERIOR 0.998f     // slice C: line fragments at or above this coverage are "interior"
#define GPGPU_STROKE_SHIFT 16      // slice C: GpGpuPoint.flags >> 16 = the block-local stroke index (gp_build_block; a
                                   //   block with more than 65 535 strokes numbers the rest 65 535: they share a level)
#define GP_GPU_CHUNK_BYTES (16u << 20)
#ifdef __ANDROID__
#define GP_GPU_BUDGET_BYTES ((uint64_t)96 << 20)
#else
#define GP_GPU_BUDGET_BYTES ((uint64_t)256 << 20)
#endif
#define GP_GPU_IDLE_FRAMES 600
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#include "math3d.h"

struct Renderer;
struct VkCtx;
struct Scene;
struct View3D;
struct GpLiveStroke;
struct GpData;
struct GpBlock;
struct Object;

// GpGpuPoint.flags
enum {
    GPGPU_START = 1u << 0,      // the stroke's first point (its cap, or the dot)
    GPGPU_END = 1u << 1,        // the stroke's last point
    GPGPU_FLAT_START = 1u << 2, // flat cap at the start (else round)
    GPGPU_FLAT_END = 1u << 3,
    GPGPU_CYCLIC = 1u << 4,     // first / last point of a closed stroke: its other neighbor is points[other]
    GPGPU_FILL = 1u << 5        // a fill vertex: not expanded, color is the fill's
};

// One point of the storage buffer (std430: GLSL struct below, 48 bytes, 16 aligned). Object space.
typedef struct GpGpuPoint {
    float pos[3];      // offset 0  (vec3)
    float radius;      // offset 12 (object units; 0 for fill vertices)
    float color[4];    // offset 16 (vec4): linear, straight alpha: the material's stroke (or fill) rgba with the
                       //   point's opacity (or the stroke's fill_opacity) in a; the layer's opacity and tint go in GpPush
    uint32_t flags;    // offset 32 GPGPU_*
    int32_t other;     // offset 36 cyclic ends: the index of the stroke's other end in this buffer (chunk-global on the
                       //   GPU: point_base + local; build-local on the CPU); -1
    float u;           // offset 40 length along the stroke from its start (object units); reserved for textures
    float softness;    // offset 44 the stroke's softness (0..1)
} GpGpuPoint;
_Static_assert(sizeof(GpGpuPoint) == 48, "GpGpuPoint must match the std430 struct in gpencil.vert");
_Static_assert(offsetof(GpGpuPoint, radius) == 12, "GpGpuPoint.radius");
_Static_assert(offsetof(GpGpuPoint, color) == 16, "GpGpuPoint.color");
_Static_assert(offsetof(GpGpuPoint, flags) == 32, "GpGpuPoint.flags");
_Static_assert(offsetof(GpGpuPoint, other) == 36, "GpGpuPoint.other");
_Static_assert(offsetof(GpGpuPoint, u) == 40, "GpGpuPoint.u");
_Static_assert(offsetof(GpGpuPoint, softness) == 44, "GpGpuPoint.softness");
// GLSL (gpencil.vert), the same layout:
//   struct GpGpuPoint { vec3 pos; float radius; vec4 color; uint flags; int other; float u; float softness; };
//   layout(std430, set = 0, binding = 0) readonly buffer GpPoints { GpGpuPoint pts[]; };
//
// The index buffer (uint32): an index v names point v >> 2 and corner v & 3 (slice D, at the top): a segment i -> j is
// (4i+2, 4i+3, 4j+0), (4i+3, 4j+1, 4j+0) (a closed stroke adds last -> first), every point has its join / cap quad
// (4p+0, 4p+1, 4p+2), (4p+1, 4p+3, 4p+2). A 1-point stroke is ONE point with START and END: its two caps make the dot.
// A fill triangle (a, b, c) of fill vertices (their own GpGpuPoint copies with GPGPU_FILL, placed in the buffer just
// before their stroke's points) is (4a, 4b, 4c).

// Push constants (std430 push_constant block, 128 bytes: the guaranteed minimum).
typedef struct GpPush {
    float mvp[16];     // offset 0   clip from object (column major, as rnd_line_push's)
    float eye[4];      // offset 64  the eye in object space (w = 1); orthographic: toward the viewer (w = 0)
    float tint[4];     // offset 80  rgb mixed into the color by a (the layer's tint, or the ghost's color)
    float viewport[2]; // offset 96  the view's size in framebuffer pixels
    float opacity;     // offset 104 the layer's opacity x the ghost's alpha
    float min_px;      // offset 108 thinnest half width in framebuffer pixels (0.5): thinner lines widen and fade instead
    uint32_t flags;    // offset 112 GPPUSH_*
    uint32_t pad0;     // offset 116
    float pad1[2];     // offset 120
} GpPush;
enum {
    GPPUSH_GHOST = 1u << 0, // drawing an onion ghost (no softness: a flat look, as Blender's)
    GPPUSH_LAYER = 1u << 1, // slice C: into the layer target (depth bands, premultiplied output, the z output)
    GPPUSH_EDGES = 1u << 2, // slice C: with GPPUSH_LAYER, the second draw of a block (edge fragments only)
    GPPUSH_FRONT = 1u << 3, // GpData.in_front: over the scene (the layer's z and the direct path's depth are 0, the near)
    // Onda 4, slice M2 (Edit Mode's selection overlay; the direct pipeline, never the layer pass): with GPPUSH_FRONT too.
    // gpencil.vert: half width = pc.min_px exactly (the point's radius ignored, fade = 1: a thin line over the stroke);
    // gpencil.frag: color = vec4(pc.tint.rgb, pc.opacity * coverage), the point's color and softness ignored. The app
    // pushes Blender's selected-stroke orange and min_px 1.0 (x the UI scale).
    GPPUSH_SELECT = 1u << 4
};
// Slice C: in the layer pass pad0 is stroke_base (uint: the ordinal of the draw's first stroke) and pad1[0] the band
// (float); pad1[1] stays 0. The names stay (no layout change; the direct path pushes 0 there as now).
_Static_assert(sizeof(GpPush) == 128, "GpPush must be 128 bytes (maxPushConstantsSize minimum)");
_Static_assert(offsetof(GpPush, eye) == 64, "GpPush.eye");
_Static_assert(offsetof(GpPush, tint) == 80, "GpPush.tint");
_Static_assert(offsetof(GpPush, viewport) == 96, "GpPush.viewport");
_Static_assert(offsetof(GpPush, opacity) == 104, "GpPush.opacity");
_Static_assert(offsetof(GpPush, min_px) == 108, "GpPush.min_px");
_Static_assert(offsetof(GpPush, flags) == 112, "GpPush.flags");
_Static_assert(offsetof(GpPush, pad1) == 120, "GpPush.pad1");
// GLSL (gpencil.vert / gpencil.frag):
//   layout(push_constant) uniform GpPush { mat4 mvp; vec4 eye; vec4 tint; vec2 viewport; float opacity; float min_px;
//                                          uint flags; uint pad0; vec2 pad1; } pc;

// Slice C: the composite's push constants (FRAGMENT stage, 0..32; std430 push_constant block).
typedef struct GpCompositePush {
    int32_t origin[2]; // offset 0  the view's top-left in framebuffer pixels: texel = ivec2(gl_FragCoord.xy) - origin
    int32_t size[2];   // offset 8  the target's size (texels outside: discarded)
    uint32_t flags;    // offset 16 0 (reserved)
    uint32_t pad[3];   // offset 20
} GpCompositePush;
_Static_assert(sizeof(GpCompositePush) == 32, "GpCompositePush must match gpencil_composite.frag");
_Static_assert(offsetof(GpCompositePush, size) == 8, "GpCompositePush.size");
_Static_assert(offsetof(GpCompositePush, flags) == 16, "GpCompositePush.flags");
// GLSL (gpencil_composite.frag):
//   layout(push_constant) uniform GpCompositePush { ivec2 origin; ivec2 size; uint flags; uint pad0, pad1, pad2; } pc;
//   layout(set = 0, binding = 0) uniform sampler2D gp_color;  layout(set = 0, binding = 1) uniform sampler2D gp_z;
// Slice C: the depth step of the bands for a depth format (see above): 2 / 65535 for D16_UNORM(_S8_UINT) (the layer's),
// 2^-23 else (not used by the viewport).
float gp_layer_band(VkFormat depth_format);
// Slice C: how many strokes fit before the layer pass clears its depth: floor(1 / (3 * band)) - 1.
uint32_t gp_layer_strokes_per_clear(VkFormat depth_format);

// The vertex shader's math, in C for the CPU raster and the tests (gpencil_gpu.c; the GLSL mirrors it line by line):
// expands vertex v (v >> 2 = point, v & 3 = corner) of pts into clip space. Width: the radius perpendicular to the segment
// and to the eye ray (pc.eye), in object units; below pc.min_px pixels it widens to min_px and *fade < 1 scales the
// alpha by (width / min_px). *across: -1..1 across the ribbon; *along: -1..1 over a cap (0 elsewhere), for the round
// caps' and the edges' antialiasing in the fragment stage. Fill vertices: their position, across = along = 0.
typedef struct GpVertexOut {
    float clip[4];
    float across, along;
    float half_px;     // the half width in pixels there (the fragment's AA band)
    float fade;
} GpVertexOut;
// Slice D: v is 4 * point + corner and the joins follow the rules at the top (miter up to GP_GPU_MITER_LIMIT, then a
// bevel); the same function serves the F12, so the bevel is the same in both by construction (tests: gpencil-render on
// a zigzag, gpencil-paridade on the same zigzag).
void gp_expand_vertex(const GpGpuPoint* pts, uint32_t count, uint32_t v, const GpPush* pc, GpVertexOut* out);
// The fragment's alpha factor (coverage) for the interpolated across / along / half_px and the softness: 1 inside, a
// one-pixel smooth edge, softness widening the falloff inward; 0 outside a round cap's disk.
float gp_fragment_coverage(float across, float along, float half_px, float softness, bool round_cap);

// The CPU side of a cache build, shared by the viewport and the F12 (gpencil_gpu.c, no Vulkan): the GpGpuPoint array, the
// index array and the draw ranges of one object at scene_frame. ghosts false: shown keyframes only (the F12). Every
// array is malloc'd and owned by the GpBuild (gp_build_free). False without memory (the build is empty).
typedef struct GpDrawRange {
    uint32_t first_index, index_count;
    int layer;
    int ghost_side;          // 0: the shown keyframe; -1 / +1: an onion ghost before / after
    float opacity;           // layer opacity x ghost alpha, as at the build (the F12 snapshot); the viewport (Onda 1) reads
    float tint[4];           //   the layer's opacity / tint and the onion's colors from GpData when it draws
    float ghost_alpha;       // the ghost's alpha alone (1: the shown keyframe): the viewport multiplies the layer's now
} GpDrawRange;
typedef struct GpBuild {
    GpGpuPoint* pts;
    uint32_t pt_count;
    uint32_t* idx;
    uint32_t idx_count;
    GpDrawRange* ranges;     // in draw order (ghosts of a layer first, then its shown keyframe; layers bottom to top)
    int range_count;
    uint64_t key;            // what it was made from (the cache's key)
    // Onda 4, slice M2: gp_build_block only (gp_build_object leaves it NULL): per block-local stroke k, [2k] the first
    // index of its LINE triangles (segments and joins, never its fill) in idx and [2k + 1] their count (contiguous: the
    // block's index order puts a stroke's line indices together). The renderer copies it into the block entry (plain
    // malloc, freed with the entry) for gp_view_draw_selection. Owned by the GpBuild (gp_build_free).
    uint32_t* stroke_lines;
    int stroke_line_count;   // strokes in it
} GpBuild;
// s is not const: the fills are made on first use (gp_block_fill), and ONLY for the strokes whose material shows a fill
// (show_fill, count >= 3, fill alpha > 0): a stroke-only material never runs the ear clipping. Built block by block with
// gp_build_block (the same bytes as before for the F12). Main thread.
bool gp_build_object(struct Scene* s, int object, int scene_frame, bool ghosts, GpBuild* out);
void gp_build_free(GpBuild* b);
// The key of an object's DRAW LIST (cheap: the shown and ghost drawings' revisions, hide, the onion's ghosts / colors,
// gp_object_style_key). Onda 1: the layers' opacity and tint are NOT in it, nor settings_rev (the UI bumps it on their
// drag); they go by push constant, read from GpData at draw time. GpBuild.key of gp_build_object is this value.
uint64_t gp_build_key(const struct Scene* s, int object, int scene_frame, bool ghosts);
// The hash of the object's material slots' styles (show_stroke, show_fill, stroke and fill rgba, slot count): with
// GpBlock.revision, the key of a block's GPU data. Never 0.
uint64_t gp_object_style_key(const struct Scene* s, const struct Object* o);
// The GPU data of one block for object o (its styles): pts (per stroke its fill vertices when its material fills, then
// its line, as push_drawing always did) and idx with every index and `other` already offset by point_base (the entry's
// place in its chunk: v = 4 * (point_base + local) + corner); ranges empty, key = gp_object_style_key. b not const: fills
// made on first use. Main thread. False without memory (out empty).
bool gp_build_block(const struct Scene* s, const struct Object* o, struct GpBlock* b, uint32_t point_base, GpBuild* out);

// --- The viewport (renderer_gpencil.c) --------------------------------------------------------------------------------
typedef struct GpView GpView;
// rp: the main render pass (its samples: vkctx_samples_for). NULL without memory or without the pipeline (Grease
// Pencil is then not drawn; the app goes on).
GpView* gp_view_create(struct Renderer* r, struct VkCtx* ctx, VkRenderPass rp);
void gp_view_destroy(GpView* gv, struct VkCtx* ctx); // after vkDeviceWaitIdle; NULL-safe
// Before the render pass (inside renderer_prepare): caches of the visible OBJ_GPENCIL objects brought to the scene frame
// (onion: some view shows the onion overlay and nothing is playing), the gone ones released (deferred), the live stroke
// (NULL: none) copied into this frame's ring.
void gp_view_prepare(GpView* gv, struct Renderer* r, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s,
                     const struct GpLiveStroke* live, bool onion);
// Inside the main pass, after the solid meshes and volumes, before the overlays (outline, gizmos): the view's Grease
// Pencil objects (visible, in the view's Local View; onion as the view's overlay says), then the live stroke.
void gp_view_draw(GpView* gv, struct Renderer* r, struct VkCtx* ctx, VkCommandBuffer cmd, const struct Scene* s,
                  const struct View3D* v, bool onion);
// Slice C. OUTSIDE any render pass, after renderer_prepare (renderer.c's renderer_view_prepass calls it last, for each
// 3D view drawn this frame, with that view's area slot): the slot's layer pass (see the top), or nothing when its key is
// unchanged or nothing shows (then the slot draws nothing in gp_view_draw_slot). live: the stroke being drawn (NULL:
// none), drawn right after the shown keyframe of ITS layer (the active one when it began), so it no longer jumps on
// release (Onda 1 drew it after everything). Main thread.
void gp_view_prepass(GpView* gv, struct Renderer* r, struct VkCtx* ctx, VkCommandBuffer cmd, const struct Scene* s,
                     const struct View3D* v, int slot, const struct GpLiveStroke* live, bool onion);
// Slice C. Inside the main pass at gp_view_draw's place: the composite of the slot's layer target when this frame's
// gp_view_prepass made or kept it for this view, else gp_view_draw (the fallback).
void gp_view_draw_slot(GpView* gv, struct Renderer* r, struct VkCtx* ctx, VkCommandBuffer cmd, const struct Scene* s,
                       const struct View3D* v, int slot, bool onion);
// Onda 4, slice M2. Inside the main pass, right after gp_view_draw_slot of the view, in Edit Mode only (renderer.c,
// when the view's mode is MODE_EDIT_GPENCIL): the selected strokes (GpDrawing.sel) of `object` at the scene frame, every
// visible layer's shown keyframe, as a thin line in `color` (linear rgb, a = opacity) over everything: the direct
// pipeline with GPPUSH_FRONT | GPPUSH_SELECT, the object's mvp. One push per (layer, block) and one vkCmdDrawIndexed
// per RUN of consecutive selected strokes of the block whose line ranges touch (stroke_lines of the entry); a block
// with no entry yet (not uploaded) is skipped this frame. Nothing uploaded, nothing allocated per frame (a scan of the
// sel bytes: O(strokes shown)), no layer pass remade (the selection is not in any key). Main thread; records only.
void gp_view_draw_selection(GpView* gv, struct Renderer* r, struct VkCtx* ctx, VkCommandBuffer cmd, const struct Scene* s,
                            const struct View3D* v, int object, const float color[4]);
// Slice C (tests, the frame log): this frame's layer passes recorded (skips not counted), strokes drawn in them, depth
// clears; and the bytes the layer targets hold now (resident images; lazily allocated depth not counted where lazy).
void gp_view_layer_stats(const GpView* gv, int* passes, int* strokes, int* clears);
void gp_view_layer_memory(const GpView* gv, uint64_t* bytes, int* targets);
// Slice C (tests): copies the slot's layer color (premultiplied, sRGB-decoded to linear floats, w x h x 4, top row
// first) and z (w x h) to host memory: a buffer copy after the pass and a vkQueueWaitIdle. False when the slot has no
// target. The test compares it with gp_render_layer of the same camera (the F12's layer).
bool gp_view_layer_read(GpView* gv, struct VkCtx* ctx, int slot, float* rgba, float* z, int w, int h);
// The last prepare (tests, the frame log). Onda 1: rebuilt = BLOCK entries built and uploaded (was: objects), bytes =
// bytes uploaded (blocks + the live stroke).
void gp_view_stats(const GpView* gv, int* rebuilt, uint64_t* bytes);
// Now: bytes of the live block entries (resident), how many entries and chunks (tests: the onion must not multiply them).
void gp_view_memory(const GpView* gv, uint64_t* resident, int* entries, int* chunks);
