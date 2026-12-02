// Shared by renderer.c and renderer_overlay.c (not part of the renderer's API): vertex and push constant layouts,
// pipeline creation and the helpers both draw with.
#pragma once
#include <math.h>

#include "platform.h"
#include "renderer.h"
#include "studiolight.h"

typedef struct LineVertex {
    float pos[3];
    float col[4];
} LineVertex;

// mesh.vert's push constants. The overlay pipelines (mesh.frag, wpaint, proxy) read the key light from the .w of
// n0..n2; the shade pipelines (shade.frag, tex.frag) read n0.w metallic, n1.w roughness, n2.w draw flags (view.glsl).
// view.glsl's DF_* draw flags (MeshPush.n2.w of the shade and textured pipelines).
#define DF_ALPHA_CLIP 2   // tex.frag: alpha under the cutoff (bits 8-15, / 255) discarded
#define DF_ALPHA_DITHER 4 // tex.frag: alpha as dithered coverage

typedef struct MeshPush {
    float mvp[16];
    float n0[4], n1[4], n2[4];
    float color[4];
} MeshPush;

typedef struct LinePush {
    float mvp[16];
    float color[4];
    float cam_fade[4];
    float params[4];
} LinePush;

typedef enum DepthCompare { DEPTH_LEQUAL = 0, DEPTH_GREATER, DEPTH_ALWAYS } DepthCompare;
typedef enum BlendMode { BLEND_NONE = 0, BLEND_ALPHA, BLEND_MUL2 } BlendMode; // MUL2: dst * src * 2 (0.5 neutral)

typedef struct PipelineDesc {
    const uint32_t* vs;
    size_t vs_size;
    const uint32_t* fs;
    size_t fs_size;
    VkPrimitiveTopology topology;
    uint32_t stride;
    VkVertexInputAttributeDescription attrs[6];
    uint32_t attr_count; // 2 when 0
    uint32_t stride2;    // a second binding (attributes with binding 1), when set; 0xffffffff: stride 0 (one value)
    bool depth_write;
    bool no_depth_test; // drawn over everything (bones seen through meshes)
    bool blend;
    bool dynamic_line_width;
    bool xray; // constant-alpha blend for see-through solid meshes
    bool dynamic_blend; // constant-alpha blend, the alpha set per draw (vkCmdSetBlendConstants)
    // renderer_overlay.c: other render passes (0: the main one), their color attachments (1 when 0; 0 for depth only:
    // set no_color), no vertex input (full-screen triangles), instanced binding 0, culling, depth bias and compare,
    // the multiply blend of the effects.
    VkRenderPass render_pass;
    uint32_t color_count;
    bool no_color;      // no color attachment at all (the shadow pass)
    bool no_color_write; // a color attachment that is not written (depth only in the main pass)
    bool no_vertex_input;
    bool instanced;     // binding 0 advances per instance
    bool cull_back;
    bool depth_bias;
    int depth_compare;  // DepthCompare
    int blend_mode;     // BlendMode (blend = true is BLEND_ALPHA)
    // renderer_matpreview.c: the fragment shader's specialization, a pipeline cache, and NULL on failure instead of
    // stopping (pipelines made on threads of their own).
    const VkSpecializationInfo* fs_spec;
    VkPipelineCache cache;
    bool may_fail;
} PipelineDesc;

VkShaderModule rnd_make_module(VkDevice device, const uint32_t* code, size_t size);
VkPipeline rnd_make_pipeline(VkCtx* ctx, VkPipelineLayout layout, const PipelineDesc* d);
// The viewport's pipelines kept on disk (viewport_pipelines.bin in the preferences folder): the app opens without the
// driver compiling them again. VK_NULL_HANDLE when there is none (rnd_make_pipeline uses it when a desc has no cache).
VkPipelineCache rnd_pipeline_cache(void);
void rnd_defer_destroy(Renderer* r, VkCtx* ctx, GpuBuffer* b);
void rnd_line_push(VkCommandBuffer cmd, VkPipelineLayout layout, mat4 mvp, const float color[4], const float cam_fade[4],
                   bool pull_forward, bool ortho, float point_size);
// MVP, normal matrix, key light (in the .w) and color, for the overlay pipelines.
void rnd_mesh_push(VkCommandBuffer cmd, VkPipelineLayout layout, const View3D* v, mat4 model, vec3 light, const float* color);
// The shade pipelines' push: MVP, normal matrix, color, metallic, roughness and draw flags (view.glsl's DF_*).
void rnd_shade_push(VkCommandBuffer cmd, VkPipelineLayout layout, const View3D* v, mat4 model, const float* color,
                    float metallic, float roughness, int flags);
// The vertex buffer that draws a mesh object in this view: the GPU skinning's, or the evaluated mesh's (also its
// index buffer and count). False when it has nothing to draw.
bool rnd_mesh_buffers(Renderer* r, const Scene* s, const View3D* v, const Object* o, bool painted, VkBuffer* vb,
                      VkBuffer* ib, uint32_t* count, const Mesh** drawn);
// Frustum culling: the object as drawn (dm, through mvp = viewproj x model) is out of the view (mat4_box_outside_clip;
// never a mesh skinned on the GPU: its bounds are the rest pose's).
bool rnd_object_culled(Renderer* r, const Scene* s, const View3D* v, const Object* o, const Mesh* dm, mat4 mvp, bool painted);
// World-space lines (line_width px) or translucent triangles (blended, depth tested) with a color per vertex.
void rnd_draw_world_verts(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const LineVertex* verts,
                          uint32_t n, bool triangles, float line_width);
// renderer_camera.c: a camera's shape (frame for its lens, sensor, shift and display size; limits) and the focus plane
// and depth of field limits of the cameras that show them
void rnd_camera_shape(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const Scene* s, int ci, const float col[4],
                      float width);
void rnd_camera_focus(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const Scene* s, bool plane, bool limits);

// The view's rectangle in framebuffer pixels, rounded (the main pass and the view's prepass targets match pixel for
// pixel).
static inline void renderer_view_pixels(const View3D* v, int* x, int* y, int* w, int* h) {
    *x = (int)floorf(v->x * v->fb_scale_x + 0.5f);
    *y = (int)floorf(v->y * v->fb_scale_y + 0.5f);
    *w = (int)floorf((v->x + v->w) * v->fb_scale_x + 0.5f) - *x;
    *h = (int)floorf((v->y + v->h) * v->fb_scale_y + 0.5f) - *y;
}

// renderer.c: the object `index` is drawn as a solid surface in this view (visible, a mesh, displayed solid, not
// hidden by the animation proxy).
bool rnd_object_solid(Renderer* r, const Scene* s, const View3D* v, const EditOverlay* edit, int index);
// renderer.c: the Sculpt Mode session that draws object `index` in place of its mesh (NULL: the mesh draws itself).
// The mesh only gets a stroke at its end: every pass that draws the object must use the session's leaves.
const struct SculptSession* rnd_sculpt_of(const Scene* s, const EditOverlay* edit, int index);
// Object i is in the overlay's mode: the mode's object, or (Edit Mode) any of the objects in it (multi-object editing).
bool rnd_local_begin(Scene* s, const View3D* v); // Local View: the left-out objects hidden while a view draws
void rnd_local_end(Scene* s, bool begun);
static inline bool rnd_in_mode(const Scene* s, const EditOverlay* edit, int i) {
    if (!edit || i < 0 || i >= s->object_count || edit->mode == MODE_OBJECT) return false;
    return i == edit->object || (edit->mode == MODE_EDIT && s->objects[i].in_edit);
}
// Binds the session's vertex and index buffers (SculptVertex, 32 bytes: position and normal where MeshVertex has them)
// and draws its leaves with the bound pipeline and push constants. False when it has nothing on the GPU.
bool rnd_sculpt_leaves(Renderer* r, VkCommandBuffer cmd, const struct SculptSession* ss);

// renderer_overlay.c
bool renderer_overlay_init(Renderer* r, VkCtx* ctx);
void renderer_overlay_shutdown(Renderer* r, VkCtx* ctx);
void renderer_overlay_collect(Renderer* r, VkCtx* ctx);
void renderer_overlay_forget_mesh(Renderer* r, VkCtx* ctx, const Mesh* m);
void renderer_overlay_frame(Renderer* r, VkCtx* ctx); // the frame's view set (once a frame)
// Material Preview's Scene World: the scene's World fitted to the HDRI model (world_preview.h), NULL: none.
// map: the World itself (world_preview_sky_map, its key), uploaded when it changes; exposure: the scene's (stops).
void rnd_set_scene_world(Renderer* r, VkCtx* ctx, const StudioHdri* h, const float* map, uint64_t key, float exposure);
// Material Preview's height fog: the scene's Volumetric Fog (or the World's volume as one, render_fog.h); NULL: none.
void rnd_set_view_fog(Renderer* r, const FogSettings* f);
// The view set layout (set 0 of the shade and textured pipelines), made on first call.
VkDescriptorSetLayout renderer_view_set_layout(Renderer* r, VkCtx* ctx);
// Writes the view's block and binds set 0 (shade_layout) with it.
void rnd_view_bind(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, int slot, const EditOverlay* edit,
                   const OverlayVis* vis);
VkPipeline rnd_shade_pipeline(Renderer* r, const View3D* v, bool xray);
VkPipeline rnd_depth_pipeline(Renderer* r);
VkPipeline rnd_depth_sculpt_pipeline(Renderer* r); // the same for the Sculpt Mode leaves (SculptVertex)
// Solid's cavity / shadow and the objects' outline over the drawn meshes (false without this frame's geometry pass).
bool rnd_effects(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, int slot, const OverlayVis* vis);
// The selection outline, visible then occluded (false without this frame's selection pass).
bool rnd_selection_outline(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, int slot);
// The view's depth from this frame's geometry pass (DEPTH_STENCIL_READ_ONLY layout), VK_NULL_HANDLE without one (the volumes).
VkImageView rnd_view_scene_depth(Renderer* r, VkCtx* ctx, int slot);
void rnd_world_background(Renderer* r, VkCommandBuffer cmd); // Material Preview's world (set 0 bound)
// The Rendered image over the view (img: none -> the plain color bg), or a plain background (Solid / Wireframe with the
// World or Viewport background). It binds its own set 0: bind the view block again after it.
void rnd_view_background(Renderer* r, VkCommandBuffer cmd, const View3D* v, const ViewImage* img, const float bg[3]);
// The mesh's triangles by material slot (an index buffer into its vertex buffer), cached.
bool rnd_slot_ranges(Renderer* r, VkCtx* ctx, const Mesh* m, VkBuffer* ibo, const uint32_t** first, const uint32_t** count);
// The edges the wireframe threshold keeps, as an index buffer of pairs into the overlay positions, cached.
bool rnd_wire_edges(Renderer* r, VkCtx* ctx, const Mesh* m, float threshold, VkBuffer* ibo, uint32_t* index_count);
bool rnd_normal_lines(Renderer* r, VkCtx* ctx, Mesh* m, int kind, float size, uint64_t shape_key, VkBuffer* vb,
                      uint32_t* vcount);

// renderer.c: staging copies recorded by renderer_prepare (flushed before the render pass), and device buffers kept
// while large enough (renderer_matpreview.c uses them).
bool rnd_upload_data(Renderer* r, VkCtx* ctx, VkBuffer dst, VkDeviceSize dst_off, const void* data, VkDeviceSize size);
// A device-to-device copy done with this frame's uploads (before the frame's reads; after earlier compute writes).
bool rnd_queue_copy(Renderer* r, VkBuffer src, VkDeviceSize src_off, VkBuffer dst, VkDeviceSize dst_off, VkDeviceSize size);
bool rnd_device_buffer_min(Renderer* r, VkCtx* ctx, GpuBuffer* b, VkDeviceSize size, VkBufferUsageFlags usage);
// renderer_overlay.c: Material Preview's corner stream of a mesh, per render vertex (= corner): its UV map (2 floats, zeros
// without one) and the attributes the materials read (rnd_mp_attr_names: two rgba as half floats, missing = 0 0 0 1),
// RND_MP_CORNER_BYTES each, cached in device memory. base: the object's own mesh (its attributes when written last).
#define RND_MP_CORNER_BYTES 24
bool rnd_uv_buffer(Renderer* r, VkCtx* ctx, const Mesh* m, const Mesh* base, bool make, VkBuffer* vb); // make: in renderer_prepare (uploads)

// renderer_matpreview.c: Material Preview's materials, the output of each material's node tree run per pixel.
bool rnd_mp_init(Renderer* r, VkCtx* ctx);
void rnd_mp_shutdown(Renderer* r, VkCtx* ctx);
// The pipeline cache on disk (also starts compiling the pipeline with every node group: the fallback).
void rnd_mp_set_cache(Renderer* r, const char* path);
// The scene's materials on the GPU (rebuilt when a material's output subtree changes; moved objects only rewrite their
// records) and this frame's descriptor set. Called by renderer_prepare (before the render pass) when a view shows
// Material Preview (materials) or Solid > Texture's channels (channels: the second block, matpreview_build_channels).
void rnd_mp_prepare(Renderer* r, VkCtx* ctx, Scene* s, bool materials, bool channels);
// The pipeline for this view (its back face culling, X-ray) and block (unit 0 the materials, 1 the channels),
// VK_NULL_HANDLE while none fits (the plain colors draw); asks for the scene's own when missing.
VkPipeline rnd_mp_pipeline(Renderer* r, const View3D* v, bool xray, int unit);
bool rnd_mp_begin(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, VkPipeline pipe, int unit); // binds it and set 1
bool rnd_mp_channels_ready(Renderer* r, const Scene* s); // the channels' block is on the GPU for these materials
// The channel view of material mat's channel (MatChannel) on an object.
void rnd_mp_push_channel(Renderer* r, VkCommandBuffer cmd, const View3D* v, mat4 model, int mat, int channel, int object);
bool rnd_mp_material(Renderer* r, int mat); // the material's surface draws with it (else: volume only, none)
void rnd_mp_push(Renderer* r, VkCommandBuffer cmd, const View3D* v, mat4 model, int mat, int object);
bool rnd_mp_compiling(Renderer* r);
// The attribute names the materials read (MatPreviewBlock.attr_name), n 0 before the block is built.
void rnd_mp_attr_names(const Renderer* r, int* n, const char (**names)[64], const bool** color);
void rnd_mp_warm(Renderer* r); // the start-up warm-up of the pipelines (every frame)
double rnd_mp_build_ms(const Renderer* r);

// renderer_dof.c: the camera's depth of field in the 3D view (Material Preview, Solid with ViewShading.dof), looking
// through a camera with depth of field (dof_view.h). rnd_dof_view (in the view's prepass) draws the view's scene into
// its own target and blurs it; the main pass then shows rnd_dof_image under the overlays.
typedef struct RendererDof RendererDof;
void rnd_dof_view(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, int slot, const EditOverlay* edit);
bool rnd_dof_image(Renderer* r, VkCtx* ctx, int slot, ViewImage* out); // this frame's result of the view, if any
void rnd_dof_collect(Renderer* r, VkCtx* ctx);                         // released images, unused slots (once a frame)
void rnd_dof_shutdown(Renderer* r, VkCtx* ctx);
// renderer.c: what the view's shading shows without the overlays (the depth of field's pass draws it), with the view's
// viewport and set 0.
void rnd_draw_view_scene(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                         int slot);
// renderer_overlay.c: the layout of image.frag's set 0 (a sampled image), the Rendered image's.
VkDescriptorSetLayout rnd_image_set_layout(Renderer* r);
