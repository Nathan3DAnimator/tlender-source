// Draws the 3D viewport: solid meshes, floor grid, selection outlines, gizmos, bones, empties, relationship lines,
// Weight Paint colors and edit-mode overlays.
#pragma once
#include <stdbool.h>

#include "scene.h"
#include "hair_gpu.h"
#include "skin.h"
#include "view3d.h"
#include "viewtex.h"
#include "vkctx.h"

// The merge preview (Merge by Distance, Merge Meshes; app_merge.c): each vertex of co whose target is another goes to
// fin[target]; drawn as a line and two points from one buffer per frame in flight, rebuilt when serial changes.
typedef struct MergePreview {
    mat4 world;
    const vec3* co;
    const uint32_t* target;
    const vec3* fin;
    uint32_t count, merged, serial;
} MergePreview;

typedef struct EditOverlay {
    int mode;           // ObjectMode of object
    int object;         // object in the mode, -1 in Object Mode
    int select_mode;    // SelectMode
    float ui_scale;
    int paint_armature; // Weight Paint: the armature deforming the painted mesh (shown in Pose Mode colors), -1
    // Pose Mode mesh picking: the control bone whose region is under the mouse (-1), highlighted from the tables
    // in pick (meshpick.h)
    const struct MeshPick* pick;
    int pick_bone;
    bool animating;     // playback or a Pose Mode transform: the views' proxies (View3D.anim_proxy) apply
    const MergePreview* merge; // the merge preview to draw, NULL
    // Edit Mode of a curve (Blender's overlay options): handles 0 none, 1 selected, 2 all; normals and their length
    int curve_handles;
    bool curve_normals;
    float curve_normal_size;
    // Sculpt Mode: the session drawn in place of its mesh (its leaves from the renderer's pools) and the overlays
    struct SculptSession* sculpt;
    const struct SculptSettings* sculpt_set;
    bool sculpt_busy; // a stroke, filter or Expand is running: the mesh lags behind the session until it ends
    float outline_width; // the selection outline's half width in framebuffer pixels (Preferences > Viewport)
    // Retopology overlay (Blender's): the edited mesh drawn see-through over the others (faces at retopo_alpha) and pulled
    // retopo_offset toward the eye, so it shows over the target it lies on
    bool retopo;
    float retopo_offset, retopo_alpha;
    // Texture Paint mode: what the painted object shows (texgpu.h; NULL outside the mode)
    const struct TexGpuView* texpaint;
    bool scene_world;   // some 3D view shows Material Preview with the Scene World (world_preview.h)
    bool material_preview; // some 3D view shows Material Preview (meshes with volume materials are baked for it)
    bool material_channels; // some 3D view shows a material channel in Solid > Texture (matchannel.h)
    const struct GpLiveStroke* gp_live; // the Grease Pencil stroke being drawn (gpencil_draw.h), NULL: none
    bool gp_onion;          // Grease Pencil onion skins: some 3D view shows them and nothing is playing
} EditOverlay;

// The image the Rendered shading shows (the app's viewport render), drawn by renderer_draw under the overlays.
typedef struct ViewImage {
    VkDescriptorSet set; // an ImGui texture (a combined image sampler), VK_NULL_HANDLE: none yet (plain background)
    float u, v;          // the image's corner in the texture (it fills the top-left part)
} ViewImage;

#define RENDERER_VIEW_SLOTS 33 // the 3D view areas (TL_MAX_VIEW3D) and the playblast's (the last): one set of targets each

typedef struct RendererOverlay RendererOverlay;

typedef struct Garbage {
    GpuBuffer buffer;
    uint64_t frame; // frame number when it was released
} Garbage;

typedef struct Renderer {
    VkPipelineLayout layout;
    // Viewport shading (renderer_overlay.c): the shade pipelines' layout (set 0 = the view block, the MatCaps and the
    // shadow map), the outline, effects and Material Preview's state, and the CPU time of the frame's prepasses (ms).
    VkPipelineLayout shade_layout;
    RendererOverlay* ov;
    double prepass_ms;
    uint32_t culled; // draws skipped by the frustum culling (rnd_object_culled), counted since the frame log read it
    VkPipeline mesh_pipeline;
    VkPipeline mesh_xray_pipeline; // View3D.xray: blended, no depth writes
    VkPipeline wpaint_pipeline;    // meshes with a color per corner (Weight Paint)
    VkPipeline proxy_pipeline;     // reduced proxies of deformed meshes while animating (skinned positions only)
    // Texture / UV Grid shading: meshes with a UV per corner and a texture (set 0 of tex_layout, from viewtex).
    VkPipelineLayout tex_layout;
    VkPipeline tex_pipeline, tex_xray_pipeline;
    VkPipelineLayout tex_udim_layout; // UDIM images: set 0 = ViewTexCache.udim_layout (tile array + tile map)
    VkPipeline tex_udim_pipeline, tex_udim_xray_pipeline;
    ViewTexCache viewtex;
    VkPipeline line_pipeline;
    VkPipeline line_ghost_pipeline; // lines without depth test: bones hidden inside meshes, faint
    // Bone overlays: bones over the meshes (no depth test) and the mesh picking highlight (on the surface); their
    // alpha is a blend constant set per draw.
    VkPipeline mesh_through_pipeline, line_through_pipeline, mesh_tint_pipeline;
    VkPipeline point_pipeline;
    VkPipeline overlay_tri_pipeline;
    VkPipeline world_tri_pipeline; // LineVertex triangles: blended, depth tested, no depth writes (renderer_camera.c)
    // Edit Mode overlay (Mesh.ov_*): edges and points from vertex positions + selection flags, the selected faces'
    // tint from the mesh's own vertex buffer (with `white`, one color for every vertex).
    VkPipeline edit_line_pipeline, edit_point_pipeline, edit_tri_pipeline, edit_tri_cage_pipeline, edit_wire_pipeline;
    // Sculpt Mode: the session's leaves (sculpt.h) from one vertex pool and one index pool (renderer.c: SculptGpu)
    VkPipeline sculpt_pipeline, sculpt_xray_pipeline;
    VkPipeline sculpt_shade[2][2]; // in the view's shading: [backface culling][X-ray]
    struct SculptGpu* sculpt_gpu;
    GpuBuffer white;
    // Uploads recorded by renderer_prepare and copied before the render pass: staging memory of the frame (a ring per
    // frame in flight, grown when a frame needs more, up to a limit; larger uploads get a buffer of their own,
    // released after the frame).
    GpuBuffer stage[TL_FRAMES_IN_FLIGHT];
    void* stage_map[TL_FRAMES_IN_FLIGHT];
    VkDeviceSize stage_used, stage_want;
    uint32_t stage_slot;
    struct UploadCopy* copies;
    uint32_t copy_count, copy_cap;
    double upload_mb, prepare_ms; // the last renderer_prepare: megabytes copied and its CPU time
    GpuBuffer grid;
    uint32_t grid_count, grid_lines; // all vertices; the floor lines (then the X, Y and Z axes, 2 vertices each)
    GpuBuffer camera_gizmo;
    uint32_t camera_count;
    GpuBuffer light_gizmo;
    uint32_t light_count;
    // Light shapes in one buffer (first vertex, count): direction line, square, disk, spot cone.
    GpuBuffer light_shapes;
    uint32_t light_shape_first[4], light_shape_count[4];
    // Bones (Blender's octahedron, unit length along +Y: solid and wire), joint spheres, empties' plain axes and a
    // unit segment along +Y (stick bones, relationship lines).
    GpuBuffer bone_solid, bone_wire, joint_solid, empty_axes, unit_line;
    uint32_t bone_solid_count, bone_wire_count, joint_solid_count, empty_axes_count;
    // Control shapes of pose bones (bone_shape_lines), one range per BoneShape.
    GpuBuffer bone_shapes;
    uint32_t bone_shape_first[BSHAPE_COUNT], bone_shape_count[BSHAPE_COUNT];
    GpuBuffer screen_quad; // the whole viewport in clip space (Fade Geometry)
    // B-Bone display: a box x, z -1..1, y 0..1 (solid, wire), drawn per segment; and the control shapes of B-Bones bent
    // along the curve, written each frame (one host-visible buffer per frame in flight).
    GpuBuffer bbone_box_solid, bbone_box_wire;
    GpuBuffer bbone_lines[TL_FRAMES_IN_FLIGHT];
    GpuBuffer merge_lines[TL_FRAMES_IN_FLIGHT]; // the merge preview (MergePreview) of each frame in flight
    uint32_t merge_serial[TL_FRAMES_IN_FLIGHT], merge_vcount[TL_FRAMES_IN_FLIGHT];
    uint32_t bbone_lines_used;
    uint64_t bbone_lines_frame;
    // Custom bone shapes (bone_shape.h): the geometry of each mesh drawn as one (ShapeGeo in renderer.c; also the loose
    // edges of visible meshes) and the shape object of each bone of the armature being drawn. Silhouettes of solid
    // shapes go to bbone_lines too.
    struct ShapeGeo* shape_geo;
    int shape_geo_count, shape_geo_cap;
    int* shape_obj;
    int shape_obj_cap;
    // Buffers released while frames in flight may still read them.
    Garbage* garbage;
    uint32_t garbage_count, garbage_cap;
    // GPU skinning (skin.h): skin_ok when the device runs it, skin_on when it is used (Preferences), skin_limit the
    // influences per vertex (0: all). One mesh's matrices are written to skin_mats before going to the GPU.
    SkinDevice skin;
    bool skin_ok, skin_on;
    bool textured_views; // this frame shows a Texture / UV Grid view (renderer_skin): renderer_prepare makes the UV buffers
    int skin_limit;
    float (*skin_mats)[12];
    uint32_t skin_mats_cap;
    float* skin_shape_w; // one mesh's shape key slot weights (shapekeys_slot_weights)
    int skin_shape_cap;
    // The last frame that skinned: meshes and vertices done on the GPU, CPU time of renderer_skin (ms)
    int skin_meshes;
    uint32_t skin_verts;
    double skin_ms;
    HairDevice hair; // hair strands and scattered objects (hair_gpu.h)
    // Particles (renderer_particles.c): the GPU simulation and the display of the particle systems, the force field
    // gizmos
    struct PartView* particles;
    // Texture Paint mode (texgpu.h): the painted object's texture sets composited and drawn on the GPU
    struct TexGpu* texgpu;
    // Liquids (renderer_liquid.c): the particles, the whitewater and the domains' boxes
    struct LiquidView* liquid;
    // Volume objects (renderer_volume.c): their 3D textures and the ray marching; the smoke simulations' GPU device
    struct VolView* volumes;
    // Grass fields (grass_gpu.h): the blades made on the GPU from the roots, one multi-draw per view
    struct GrassGpu* grass;
    struct CrowdGpu* crowd; // crowds (crowd_gpu.h): every agent blended from its type's pose cache, instanced
    struct RainGpu* rain; // the rain's drops, splashes and drips (rain_gpu.h)
    // Material Preview's materials (renderer_matpreview.c): the node programs of the scene's materials run per pixel
    struct MatPreviewGpu* mp;
    struct RendererDof* dof; // the viewport's depth of field (renderer_dof.c), made on first use
    // Reference images (renderer_refimage.c): camera backgrounds and image empties
    struct RefImageView* refimg;
    struct SplatRenderer* splats; // Gaussian splats (renderer_splat.c)
    struct GpView* gpencil;       // Grease Pencil strokes (gpencil_gpu.h, renderer_gpencil.c); NULL: not drawn
} Renderer;

bool renderer_init(Renderer* r, VkCtx* ctx);
void renderer_shutdown(Renderer* r, VkCtx* ctx);
// Frees released buffers and textures once no frame in flight can use them. Call after vkctx_begin_frame.
void renderer_collect_garbage(Renderer* r, VkCtx* ctx);
// Releases a mesh's GPU buffers (deferred) so they are rebuilt or dropped, with those of its deformed copy and of its
// Weight Paint colors.
void renderer_release_mesh(Renderer* r, VkCtx* ctx, Mesh* m);
// Releases the Sculpt Mode pools (deferred; renderer_prepare also does it when no session is drawn).
void renderer_release_sculpt(Renderer* r, VkCtx* ctx);
// Which meshes get their edge lines this frame (renderer_skin, renderer_prepare): the selected ones (some view shows
// their edges), all of them (X-ray, wireframes).
enum { RENDERER_LINES_SELECTED = 1, RENDERER_LINES_ALL = 2 };
// The frame's GPU skinning, recorded before the render pass: every deformed mesh whose deformation changed and that
// is not drawn from its CPU copy (the painted mesh, textured views) gets its matrices uploaded and its vertices
// written by the compute shader. It also sets Scene.gpu_skinning (on while the device runs it and skin_on).
void renderer_skin(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, int paint_object, bool textured_view,
                   int line_mode); // line_mode: RENDERER_LINES_* (which meshes also get their edge lines)
// The frame's mesh uploads, recorded before the render pass (after renderer_skin): vertex and index buffers of the
// meshes that changed (only the changed ranges after mesh_update_positions_verts) and the Edit Mode overlay of the
// edited mesh (edit, NULL: none) and the edge lines (positions + edges) of the selected meshes (lines has
// RENDERER_LINES_SELECTED: some view shows their edges) or of all (RENDERER_LINES_ALL: X-ray, wireframes), into
// device memory. renderer_draw still uploads what this missed (into host memory).
void renderer_prepare(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const EditOverlay* edit, int lines);
// The mesh object is drawn from the GPU skinning's buffers this frame.
bool renderer_skinned(const Renderer* r, const Scene* s, const Object* o);
// Material Preview's pipeline cache file (renderer_matpreview.c); it then starts compiling the pipeline with every node group.
void renderer_matpreview_cache(Renderer* r, const char* path);
// Material Preview in this view still waits for its materials' pipeline (the plain colors draw meanwhile).
bool renderer_matpreview_waiting(Renderer* r, const View3D* v);
// How many views' depth of field (renderer_dof.c) were blurred in VkCtx frame `since` or later (tests).
int renderer_dof_views(const Renderer* r, uint64_t since);
// The passes of a 3D view (area slot `slot`, 0 .. RENDERER_VIEW_SLOTS - 1) before the main render pass, after
// renderer_prepare: the selection outline's ids and depth, the geometry of Solid's screen-space effects (the objects'
// outline, cavity, shadow) and, once a frame, the shadow map; only what the view's options use.
void renderer_view_prepass(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, int slot,
                           const EditOverlay* edit);
// Records draw commands into the active render pass, clipped to the viewport rectangle: the view's shading (Wireframe,
// Solid, Material Preview, or the Rendered image under depth-only meshes) and its overlays. slot: as for the prepass;
// image: the Rendered view's image (NULL: none).
void renderer_draw(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                   int slot, const ViewImage* image);
// The popovers' preview of a MatCap (kind 0), a studio light (1) or a world HDRI (2): an ImGui texture and the cell's
// uv rectangle (u0, v0, u1, v1) in it. VK_NULL_HANDLE when it could not be made.
VkDescriptorSet renderer_preview_texture(Renderer* r, int kind, int index, float uv[4]);
// Releases the ImGui textures of the previews (before the ImGui backend shuts down).
void renderer_overlay_release_imgui(Renderer* r);

// --- Particles (renderer_particles.c) -----------------------------------------------------------------------------
typedef struct PartView PartView;
PartView* part_render_create(VkCtx* ctx); // NULL without memory; without the compute pipeline particles stay on the CPU
void part_render_destroy(PartView* pr, VkCtx* ctx);
// The frame's particle work before the render pass (after renderer_skin): GPU steps, uploads of CPU states.
void part_render_prepare(PartView* pr, VkCtx* ctx, VkCommandBuffer cmd, Scene* s);
// Draws the particle systems and the force field gizmos of a view (inside the render pass, after the solid meshes).
void part_render_draw(PartView* pr, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, bool systems, bool fields);
struct PartGpuDevice* part_render_sim(PartView* pr); // the simulation device, NULL without one

// --- Volume objects (renderer_volume.c) -------------------------------------------------------------------------------
typedef struct VolView VolView;
VolView* vol_render_create(VkCtx* ctx); // NULL without memory (volumes not drawn); also the smoke simulations' GPU
void vol_render_destroy(VolView* vv, VkCtx* ctx);
// Uploads what changed (before the render pass, renderer_prepare).
// material_preview: some view shows Material Preview (the meshes with volume materials are baked for it).
void vol_render_prepare(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, bool material_preview);
// The view needs the scene's depth (the geometry prepass): a volume is drawn in it.
bool vol_render_wants_depth(const VolView* vv, const Scene* s, const View3D* v);
// Draws the view's volume objects (inside the render pass, after the solid meshes; not in Rendered).
void vol_render_draw(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, Renderer* r, Scene* s, const View3D* v, int slot, vec3 key_light);
double vol_render_upload_ms(const VolView* vv);
void vol_render_box_lines(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, Renderer* r, Scene* s, int object, mat4 mvp,
                          const float color[4], bool ortho);
