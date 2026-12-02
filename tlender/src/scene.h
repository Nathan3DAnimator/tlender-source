// Scene data: objects (mesh, camera, light) and their meshes. The arrays grow as needed: no fixed limit, only memory.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "action.h"
#include "armature.h"
#include "collection.h"
#include "colormgmt.h"
#include "curve.h"
#include "gpencil.h"
#include "hair.h"
#include "imageout.h"
#include "math3d.h"
#include "material.h"
#include "mesh.h"
#include "modifier.h"
#include "particles.h"
#include "physics.h"
#include "rig.h"
#include "rigidbody.h"
#include "smoke.h"
#include "snap_settings.h"
#include "world.h"
#include "volumetrics.h"
#include "retopo_settings.h"
#include "rt_settings.h"
#include "dlss_settings.h"
#include "light.h"
#include "refimage.h"
#include "camera.h"
#include "denoise.h"
#include "rain.h"
#include "keyplane.h"

#define TL_NAME_LEN 64
#define TL_CACHE_PATH_LEN 260

typedef enum ObjectType { OBJ_MESH, OBJ_CAMERA, OBJ_LIGHT, OBJ_ARMATURE, OBJ_EMPTY, OBJ_CURVE, OBJ_HAIR, OBJ_VOLUME, OBJ_GPENCIL, OBJ_TYPE_COUNT } ObjectType;
// Parent relation (Blender's parent_type): the object follows its parent object, or a bone of its parent armature
// (at the bone's tail, as in Blender).
// How the viewport draws an object (Blender's display_type, the values of its enum after Textured/Solid).
typedef enum ObjectDisplayType { DISPLAY_SOLID = 0, DISPLAY_WIRE = 1, DISPLAY_BOUNDS = 2 } ObjectDisplayType;
typedef enum ParentType { PARENT_OBJECT = 0, PARENT_BONE = 1 } ParentType;
// Light types and area shapes (Blender's; the light types equal the kernel's KLIGHT_*).
typedef enum LightType { LIGHT_POINT = 0, LIGHT_SUN = 1, LIGHT_SPOT = 2, LIGHT_AREA = 3 } LightType;
typedef enum AreaShape { AREA_SQUARE = 0, AREA_RECTANGLE = 1, AREA_DISK = 2, AREA_ELLIPSE = 3 } AreaShape;

// --- Animation ------------------------------------------------------------------
// Keys live in actions (action.h): each object has one per animation layer (Object.layer_action). The layers are
// Maya's Animation Layers, a stack for the whole scene: the base layer at the bottom, then additive or override
// layers with a weight (keyable), mute, solo and lock.
#define TL_MAX_ANIM_LAYERS 16
#define TL_LAYER_NAME_LEN 64

typedef enum LayerMode {
    LAYER_ADDITIVE = 0,    // adds its curves (offsets) times the weight to the layers below
    LAYER_OVERRIDE,        // replaces the layers below, blended with them by the weight (Maya's Override Passthrough)
    LAYER_OVERRIDE_REST,   // replaces, blended with the rest values by the weight (Maya's Override)
    LAYER_MODE_COUNT
} LayerMode;
// Bone rotations of a layer: per quaternion component, or as a rotation (Maya's Rotation Accumulation by Layer).
typedef enum LayerRotMode { LAYER_ROT_COMPONENT = 0, LAYER_ROT_QUATERNION } LayerRotMode;
// Scale of additive layers: multiplies (Maya's default) or adds.
typedef enum LayerScaleMode { LAYER_SCALE_MULTIPLY = 0, LAYER_SCALE_ADD } LayerScaleMode;

typedef struct AnimLayer {
    char name[TL_LAYER_NAME_LEN];
    float weight;        // 0..1 (the weight curve wins when it has keys)
    int mode;            // LayerMode (the base layer is always a full override)
    int rot_mode;        // LayerRotMode
    int scale_mode;      // LayerScaleMode
    bool mute, solo, lock;
    bool ghost;          // onion skin of this layer's result (the viewport draws it)
    float color[3];      // shown in the layer list and on its keys
    FCurve weight_curve; // keyed weight (keys own memory: anim_layers_copy)
} AnimLayer;

// Timeline markers (Blender's): a named frame.
typedef struct TimeMarker {
    char name[TL_NAME_LEN];
    int frame;
    bool select;
    char owner[TL_NAME_LEN]; // "" every character, else the character's object (animtools.h; .tlend v72 "mkown")
    // The camera bound to it (Blender's marker.camera, Ctrl+B in the timeline): the camera object's name, "" none.
    // From its frame on the scene films through it (shots.h: markers_camera_at; .tlend v94 "mkcam")
    char camera[TL_NAME_LEN];
} TimeMarker;

typedef enum PrimitiveType {
    PRIM_PLANE,
    PRIM_CUBE,
    PRIM_UV_SPHERE,
    PRIM_ICO_SPHERE,
    PRIM_CYLINDER,
    PRIM_CONE,
    PRIM_TORUS,
    PRIM_COUNT
} PrimitiveType;

typedef struct Object {
    char name[TL_NAME_LEN];
    ObjectType type;
    vec3 loc;
    vec3 rot;   // Euler XYZ, radians
    vec3 scale;
    float color[3];
    bool selected;
    bool visible;
    int mesh;   // index in Scene.meshes, -1 for non-mesh objects
    float cam_lens_mm;
    int light_type;      // LightType
    float light_power_w; // power (W), or the sun's strength (W/m^2)
    float light_color[3];
    float light_radius;  // point and spot: soft shadow size (m)
    float light_spot_size, light_spot_blend; // spot: full cone angle (radians) and edge softness
    float light_angle;   // sun: angular diameter (radians)
    int light_shape;     // area: AreaShape
    float light_size, light_size_y; // area: size along X (and Y for rectangles and ellipses), m
    int mat_slots[TL_MAX_SLOTS]; // material index per slot, -1 = empty slot
    int slot_count, active_slot;
    int layer_action[TL_MAX_ANIM_LAYERS]; // its action on each animation layer (Scene.actions), -1: none
    int anim_graph;      // AnimGraph driving its bones (Scene.graphs), -1: none
    bool anim_graph_on;  // the graph is applied (off: the keyed layers only)
    // Hierarchy: world = parent world * parent_inv * local (loc/rot/scale are relative to the parent, as in Blender).
    int parent;          // object index, -1: none
    int parent_type;     // ParentType
    char parent_bone[TL_NAME_LEN]; // PARENT_BONE: bone of the parent armature
    mat4 parent_inv;     // Blender's matrix_parent_inverse (the parent's world matrix when parented, inverted)
    mat4 parent_mat;     // runtime: parent world * parent_inv and the object constraints' effect (rig_eval.c), from
                         // scene_update_world; the identity for a root without constraints
    int armature;        // OBJ_ARMATURE: index in Scene.armatures
    int curve;           // OBJ_CURVE: index in Scene.curves (its evaluated mesh is Object.mesh, made by scene_evaluate)
    int hair;            // OBJ_HAIR: index in Scene.hairs (its surface: Hair.surface; drawn in the surface's space)
    uint64_t curve_key;  // runtime: what the evaluated mesh was made from (0: to be made)
    int gpencil;         // OBJ_GPENCIL: index in Scene.gpencils (gpencil.h), -1 for the other types
    int deform_armature; // mesh: the Armature modifier's object (an armature), -1: no modifier
    bool deform_modifier; // the mesh has an Armature modifier (its object may still be empty)
    bool deform_preserve_volume; // the Armature modifier's Preserve Volume (dual quaternions; deformed on the CPU)
    // ...mixed per vertex with the plain matrices (I20): the vertex group whose weight is how much of the dual
    // quaternion result each vertex takes; "" = all of it (.tlend v92)
    char deform_dq_blend[TL_VGROUP_NAME_LEN];
    float empty_size;    // OBJ_EMPTY: plain axes size
    char deform_name[TL_NAME_LEN]; // the Armature modifier's name ("Armature")
    // Mesh Sequence Cache modifier (Blender's; io_abc.h): the mesh's vertices, or the whole mesh where its topology
    // changes, come from an Alembic file at each frame (scene_evaluate reads them; an Armature modifier then waits).
    bool cache_modifier;   // the object has the modifier
    bool cache_on;         // enabled (off: the mesh as stored)
    bool cache_interpolate; // vertices blended between samples (Blender's Vertex Interpolation)
    int8_t cache_forward, cache_up; // the file's axes (IoAxis) the importer used
    char cache_name[TL_NAME_LEN];       // the modifier's name ("MeshSequenceCache")
    char cache_path[TL_CACHE_PATH_LEN]; // the .abc file
    char cache_object[TL_CACHE_PATH_LEN]; // the Alembic object ("/Cube/CubeShape")
    // Viewport display and render visibility (Blender's display_type and hide_render): boolean cutters show as wire
    // and stay out of the render.
    uint8_t display_type; // ObjectDisplayType
    bool hide_render;
    // Physics (Blender's ob.field and ob.collision, physics.h): the object is a force field (empties made by Add > Force
    // Field, or any object), and a mesh collides with particles (its Collision modifier).
    PhysField field;
    PhysCollision collision;
    // Collections (collection.h): the object's own eye (Blender's hide_set; `visible` is the result with its
    // collections, made by scene_colls_update) and what its collections take away (runtime).
    bool hide;
    bool coll_hide_render, coll_hide_select;
    // Instancing (Blender's instance_type / instance_collection): an empty drawing and rendering a collection
    uint8_t instance_type;   // ObjectInstanceType
    int instance_collection; // index in Scene.colls, -1
    // A Lattice object (lattice_object.h, plan item M7b): a mesh object whose vertices are the control points of a cage
    // of lattice_u x lattice_v x lattice_w points joined by loose edges (0: not a lattice). The Lattice modifier reads it.
    uint8_t lattice_u, lattice_v, lattice_w;
    uint8_t lattice_interp;  // a LatticeInterp per axis, 2 bits each: u, v << 2, w << 4
    // Rigid body (Blender's ob.rigid_body, rigidbody.h): type RB_NONE = not a rigid body
    RigidBodySettings rigid;
    // Fire and smoke (smoke.h): OBJ_VOLUME: its slot in Scene.volumes (volume_object.h); any object: an emitter and / or a
    // collider of the smoke domains (Blender's Fluid Flow / Effector)
    int volume;
    SmokeObject smoke;
    // Lighting (light.h): a light's settings beyond the basic ones (temperature, exposure, spread, IES, gobo, aim
    // target, solo) and any emitter's light group and light / shadow linking
    LightSettings lx;
    // Runtime (not saved): the object is in Edit Mode, alone or with others (App.edit_objects): scene_evaluate shows
    // its Edit Mode modifiers, the renderer its edit overlay.
    bool in_edit;
    // Runtime (not saved): the 3D views (bit = the view's slot) whose Local View shows it (View3D.local_bit).
    uint32_t local_views;
    // Reference images (refimage.h): an image empty (empty_display EMPTY_DISPLAY_IMAGE) shows ref[0] on a plane
    // (Blender's empty image, its ImageUser on the object); a camera shows its background images ref[] when looking
    // through it (Blender's Camera > Background Images, show_ref_images = its show_background_images).
    uint8_t empty_display; // EmptyDisplay
    bool show_ref_images;
    // Gaussian splats (sugestão #73; renderer_splat.c): a mesh of points with the splat attributes (splat_color rgba,
    // splat_scale, splat_rot wxyz) drawn as splats instead of points. .tlend v90 "psplat"
    bool show_splats;
    float splat_scale;   // multiplies every splat's size (1); 0 counts as 1
    RefImage ref[TL_REF_IMAGES];
    // OBJ_CAMERA (camera.h): projection, sensor, shift, clipping, depth of field and viewport display (the lens is
    // cam_lens_mm)
    CameraSettings cam;
    // Render layers (render_layers.h; Blender's is_shadow_catcher / is_holdout): a shadow catcher only receives the
    // shadows of the others (the tracked ground), a holdout cuts the objects behind it out of the image
    bool is_shadow_catcher, is_holdout;
    bool rl_excluded, rl_holdout; // runtime: the render layer being rendered leaves it out / holds it out (view_layer_apply)
    ObjectRain rain; // under the rain (rain.h, wave 0.11): its own wetness or the map's, drying time, porosity
    // The key's image plane (keyplane.h, .tlend v104): a mesh object showing the footage cut out by a mask, in front of
    // its parent camera; a curve object with keyplane_area set is an area of that plane (its name) adding to its alpha
    KeyPlane keyplane;
    char keyplane_area[TL_NAME_LEN];
    // Maya's rotate and scale pivots apart from the origin (plan item MI31, object_pivot.h): points of the object's
    // own space and the translations that keep it in place when they move. All zero: Blender's matrix, unchanged.
    vec3 rot_pivot, rot_pivot_t, scale_pivot, scale_pivot_t;
} Object;

// The object has a pivot apart from its origin (object_local_matrix then takes Maya's form).
static inline bool object_has_pivots(const Object* o) {
    const float* p[4] = { &o->rot_pivot.x, &o->rot_pivot_t.x, &o->scale_pivot.x, &o->scale_pivot_t.x };
    for (int k = 0; k < 4; k++)
        if (p[k][0] != 0.0f || p[k][1] != 0.0f || p[k][2] != 0.0f) return true;
    return false;
}

typedef enum ObjectInstanceType { OBJ_INSTANCE_NONE = 0, OBJ_INSTANCE_COLLECTION = 1 } ObjectInstanceType;
// Rendered: visible and not out of the render (its own Disable in Renders or a collection's)
static inline bool object_renders(const Object* o) {
    return o->visible && !o->hide_render && !o->coll_hide_render && !o->rl_excluded;
}

// Transform pivot point (Blender's tool_settings.transform_pivot_point, same order as its menu).
// PIVOT_CLICK (Modo's action center by a click, MR-D): a click on the mesh sets the center and the axes (its normal) of
// the next transforms (XformCtx.click_*); without one, the median.
typedef enum PivotPoint {
    PIVOT_BOUNDS = 0, PIVOT_CURSOR, PIVOT_INDIVIDUAL, PIVOT_MEDIAN, PIVOT_ACTIVE, PIVOT_CLICK, PIVOT_COUNT
} PivotPoint;
// Transform orientation (Blender's transform_orientation_slots[0], same order as its menu).
typedef enum TransformOrientation {
    ORIENT_GLOBAL = 0, ORIENT_LOCAL, ORIENT_NORMAL, ORIENT_GIMBAL, ORIENT_VIEW, ORIENT_CURSOR, ORIENT_PARENT, ORIENT_COUNT
} TransformOrientation;

typedef enum RenderDevice { RENDER_CPU = 0, RENDER_GPU = 1 } RenderDevice;
// Ray Tracing: the path tracer with Cycles' conventions. Render X: the faster, slightly biased renderer inspired by
// Redshift (kernel/kernel_renderx.h).
// Real-Time: the rasterized, GPU-driven engine for the viewport and quick finals (rt_engine.h).
typedef enum RenderEngine { RENDER_ENGINE_RT = 0, RENDER_ENGINE_X = 1, RENDER_ENGINE_REALTIME = 2 } RenderEngine;

// Motion blur: where the shutter opens around the frame (Blender's motion_blur_position), rolling shutter (Cycles')
typedef enum MotionBlurPosition { MB_POSITION_START, MB_POSITION_CENTER, MB_POSITION_END } MotionBlurPosition;
typedef enum RollingShutter { MB_ROLLING_NONE, MB_ROLLING_TOP } RollingShutter;
// Where the sensor's reading starts on the image: the top row first (a phone held sideways), the bottom row, the left
// column, or the right column (a phone held upright: its sensor's lines are the video's columns).
typedef enum RollingAxis { ROLL_ROWS_TOP = 0, ROLL_ROWS_BOTTOM, ROLL_COLS_LEFT, ROLL_COLS_RIGHT } RollingAxis;
// Pixel filter (Cycles' FilterType) and the denoiser's prefilter of its guides (Cycles' DenoiserPrefilter)
typedef enum PixelFilter { PIXEL_FILTER_BOX = 0, PIXEL_FILTER_GAUSSIAN = 1, PIXEL_FILTER_BLACKMAN_HARRIS = 2 } PixelFilter;
#define MB_CURVE_POINTS 17

// Render settings (Blender's Output/Render/World properties, simplified).
typedef struct RenderSettings {
    int res_x, res_y, res_percent;
    int samples;
    int max_bounces;    // total
    int diffuse_bounces, glossy_bounces, transmission_bounces, volume_bounces, transparent_bounces;
    int world_volume;   // material whose Volume output fills the World, -1 = none
    float volume_step;  // ray marching step of volumes that vary in space (m)
    int volume_max_steps;
    float exposure;     // stops
    int view_transform; // ViewTransform (colormgmt.h)
    int look;           // ViewLook
    float gamma;        // display gamma (Blender's view_settings.gamma)
    float world_color[3];
    float world_strength;
    int device;   // RenderDevice (GPU falls back to CPU without hardware ray tracing)
    int denoise;  // run Open Image Denoise on the finished image
    int engine;   // RenderEngine
    // Render X: adaptive sampling (samples is the maximum), irradiance cache for the secondary GI bounces
    int x_min_samples;
    float x_threshold;    // noise threshold; 0 = every pixel takes all the samples
    int light_tree;       // many lights: picked by a light tree seen from each point (Cycles' Light Tree; .tlend "ltree")
    int adaptive;         // Ray Tracing: adaptive sampling with x_min_samples / x_threshold (Cycles' Noise Threshold, off by default;
                          // Render X: always, by x_threshold > 0). Files before it: off (their images as they were)
    int x_gi_cache;
    float x_cache_radius; // cache cell size in pixels (Redshift's Screen Radius)
    int x_cache_passes;   // prepass iterations
    OutputSettings out;   // Output properties: file format, path, video (imageout.h)
    // Motion blur (Blender's render.use_motion_blur, motion_blur_shutter / _position / _shutter_curve and Cycles' motion
    // steps and rolling shutter; kernel_motion.h)
    bool motion_blur;
    float mb_shutter;          // frames the shutter is open (0.5)
    int mb_position;           // MotionBlurPosition (Center)
    int mb_steps;              // Cycles' motion steps: 2^steps + 1 positions over the shutter (1: 3), at most MB_MAX_STEPS
    int mb_rolling;            // RollingShutter (None)
    float mb_rolling_duration; // Cycles' rolling shutter duration (0.1)
    // The footage's rolling shutter (R5): the sensor's read-out time in frames (the clip's seconds x the frame rate;
    // 0: none) and where it starts (RollingAxis). Without Motion Blur each line of the render sees the scene at the
    // moment the sensor read it, with no blur (the camera of a tracked shot lines up with the plate line by line).
    float rolling_readout;
    int rolling_axis;
    float mb_curve[MB_CURVE_POINTS]; // shutter curve: openness at x = i / (MB_CURVE_POINTS - 1) of the shutter (all 1)
    bool pass_vector;          // Output > Passes > Vector (render_read_vectors), also without motion blur
    // S35: with Motion Blur, also what a simulation or an instancer moves: hair on a moving surface, particles (spheres
    // and instanced objects, by their velocity), collection instances and the gas of volumes with a "velocity" grid.
    // Off by default (an old scene renders as before).
    bool mb_extra;
    RtSettings rt;        // the Real-Time engine (rt_settings.h)
    // Film: the pixel filter (Cycles' pixel_filter_type and filter_width; both path tracers sample it) and the
    // denoiser's prefilter of its albedo and normal guides (Cycles' denoising_prefilter)
    int filter_type;       // PixelFilter (Blackman-Harris)
    float filter_width;    // px (1.5)
    int denoise_prefilter; // DenoisePrefilter (Accurate)
    // Ctrl+F12: the denoise follows the frames (each frame starts from the last one reprojected by the motion: no
    // blinking noise). Every engine; on by default (.tlend v101: the film line's 5th number)
    bool denoise_temporal;
    // Film > Transparent (Blender's render.film_transparent, .tlend v90): the World lights the scene but isn't seen
    // behind it; the render gets an alpha (PNG / EXR keep it, the render window draws a checkerboard behind it)
    bool film_transparent;
    DlssSettings dlss[DLSS_ENGINES]; // DLSS per render engine (dlss_settings.h, dlss.h)
    FogSettings fog;       // volumetric fog of the whole scene (volumetrics.h, World > Volumetric Fog; R2, .tlend v84)
} RenderSettings;

typedef struct Scene {
    Object* objects;     // object_count in use, object_cap allocated
    int object_count, object_cap;
    int active; // index of the active object, -1 if none
    Mesh* meshes;        // slots (Mesh.used); mesh_cap allocated, indices stay valid while the slot is used
    int mesh_cap;
    int mesh_hint;       // scene_alloc_mesh looks for a free slot from here first
    Material* materials; // material_count in use, material_cap allocated
    int material_count, material_cap;
    Armature* armatures; // slots (Armature.used), like meshes
    int armature_cap;
    Curve* curves;       // slots (Curve.used), like armatures
    int curve_cap;
    Hair* hairs;         // slots (Hair.used), like curves
    int hair_cap;
    int* eval_order;     // runtime: scene_update_world's object order (parents first) and its marks
    uint8_t* eval_mark;
    int eval_cap;
    RenderSettings render;
    // Timeline (Blender defaults: frames 1-250 at 24 fps)
    int frame_start, frame_end, frame_current;
    float fps;
    vec3 cursor;         // the 3D cursor: where new objects go (Blender's scene.cursor)
    vec3 cursor_rot;     // its rotation (Euler XYZ, radians): the Cursor orientation
    // Transform settings (Blender's tool settings): pivot point, Only Locations, orientation (xform.h)
    int pivot_point;     // PivotPoint (Median Point)
    bool pivot_only_loc;
    int orientation;     // TransformOrientation (Global)
    // Auto Merge Vertices (Blender's tool_settings.use_mesh_automerge): after a transform in Edit Mode the selected
    // vertices merge into the others within auto_merge_dist; Split Edges & Faces (use_mesh_automerge_and_split) cuts the
    // edges and faces they land on too. Saved (.tlend v31), as Blender keeps it in the scene.
    bool auto_merge, auto_merge_split;
    float auto_merge_dist; // 0.001
    SnapSettings snap;   // snapping (Shift+Tab), as Blender's tool settings
    struct SculptSettings* sculpt; // Sculpt Mode's tool settings and brushes (sculpt.h), NULL until used
    SceneRetopo retopo;  // retopology: target, overlay, tool and automatic settings, guides (retopo_settings.h)
    // Animation: actions (slots, like meshes), the layer stack, AnimGraphs (slots), markers
    Action* actions;
    int action_cap;
    AnimLayer layers[TL_MAX_ANIM_LAYERS];
    int layer_count;     // at least 1 (the base layer)
    int layer_active;    // where keys go
    // The scene's own curves (animprop.h: render settings, color management, the World's nodes), -1: none. One action,
    // no layers (.tlend v94 "sceneact")
    int scene_anim_action;
    uint8_t animprop_dirty; // runtime: what animated properties changed since animprop_flush (APD_*)
    struct AnimGraph* graphs;
    int graph_cap;
    TimeMarker* markers;
    int marker_count, marker_cap;
    bool lock_markers;   // Blender's Lock Markers (ToolSettings.lock_markers): markers can't be moved, renamed or deleted
    bool use_preview;    // Blender's preview range (playback loops inside it)
    int preview_start, preview_end;
    bool anim_stepped;   // view option: every curve evaluates constant (blocking), keys unchanged
    bool keys_no_selonly; // timeline: keys of every object, not only the selected ones (Blender's SCE_KEYS_NO_SELONLY)
    bool lock_frame_range; // Limit to Frame Range: the playhead can't be scrubbed out of the scene / preview range
    struct ChannelSets* chsets; // channel sets, selection sets and character sets (channel_set.h), NULL: none
    struct NlaData* nla; // non-linear animation: the objects' tracks and strips (nla.h), NULL: none
    struct AnimRuntime* anim_rt; // runtime of the AnimGraphs (simulation state); not saved, not undone
    // Rig primitives (rig.h): custom properties, drivers, object constraints; the evaluation graph (runtime)
    RigData rig;
    struct RigRuntime* rig_rt;   // not saved, not undone
    struct SceneEvalRt* eval_rt; // scene_eval.h: statistics and profiler of scene_evaluate (not saved, not undone)
    // Runtime: the viewport skins the deformed meshes on the GPU (skin.h), so scene_evaluate leaves their CPU copies
    // for object_eval_mesh to compute when something reads them. Off (tests, no device): computed right away.
    bool gpu_skinning;
    bool deform_frozen;  // runtime: the deformed meshes keep their shape (Skip Deformation While Dragging)
    // The solvers take their colliders as signed distance grids made on the GPU (sim_sdf.h, S2 of the plan): an
    // animated character goes from the GPU skinning to the grids without its deformed mesh on the CPU. Off: each
    // solver voxelizes on the CPU as before. Saved ("sim_gpu_colliders" line of the .tlend).
    bool sim_gpu_colliders;
    // Images (imagelib.h, Blender's bpy.data.images): every image the Image Texture nodes use, plus the ones opened
    // or made in the Image Editor
    struct SceneImage* images;
    int image_count, image_cap;
    // External data (extdata.h, File > External Data): absolute_paths keeps every path absolute in the .tlend (Make
    // Paths Absolute; off: the files inside its folder are stored "//sub/x.png", #160); autopack packs every file into
    // the .tlend on each save (Blender's Automatically Pack Resources, #159)
    bool absolute_paths;
    bool autopack;
    // The modifier stacks of the objects (modifier.h)
    ModStack mods;
    // Particle systems (particles.h): settings datablocks and the systems on their emitters; the simulation state is
    // runtime (not saved, not undone). Gravity of the physics (Blender's scene.gravity, use_gravity).
    ParticleData particles;
    struct ParticlesRuntime* particles_rt;
    vec3 gravity;
    bool use_gravity;
    // Collections (collection.h): the tree, the object links, the active one
    SceneCollections colls;
    // Texturing (texpaint.h): the projects of the textured objects (texture sets, layers, painted texels); made on first
    // use, NULL without any. Its runtime caches (texcomp.c) are not copied by undo.
    struct TexPaintData* tex;
    // Rigid Body World (rigidbody.h): settings and constraints; the solver's state is its runtime (rigid.rt)
    RigidWorld rigid;
    // Destruction and foliage (destruction.h, foliage.h): fractured objects with their glue, and the plants; made on
    // first use, NULL without any. Their simulation state is runtime (not undone).
    struct DestructionData* destruction;
    struct FoliageData* foliage;
    // Volume objects' data (volume_object.h): slots like the curves; files, sequences and smoke domains (their caches are
    // runtime, keyed by VolumeData.uid)
    struct VolumeData* volumes;
    int volume_cap;
    // Grease Pencil data (gpencil.h): slots like the hairs; gp_tool: the Draw Mode settings (gpencil_draw.h), NULL until used
    GpData* gpencils;
    int gpencil_cap;
    struct GpToolSettings* gp_tool;
    // Lighting (light.h): light groups and the mixer, the IES and gobo files of the lights, the Light Editor's unit
    SceneLighting lighting;
    // The World (world.h): its node tree (NULL: the constant world of RenderSettings) and its sampling settings
    World world;
    // The compositor (compositor.h): the scene's compositing node tree (Blender 5.x's compositing_node_group),
    // NULL without one, and Render > Post Processing > Compositing. The results are runtime (app).
    struct NodeTree* comp_tree;
    bool use_compositing;
    // The sequencer (sequencer.h): sounds, channels, the sound and video strips and the scene's audio settings; NULL
    // until used. use_sequencer: Render > Post Processing > Sequencer (F12 and Ctrl+F12 render the edit when it has
    // picture strips, seq_render.h)
    struct Sequencer* seq;
    bool use_sequencer;
    SafeAreas safe_areas; // the camera view's safe areas (Blender's scene.safe_areas, camera.h)
    // The scene's camera (Blender's scene.camera): the camera object's name, "" none (render_find_camera then takes the
    // active camera or the first one, as before). Set only on purpose: Numpad 0 on a selected camera, Ctrl+Numpad 0, a
    // .blend's scene.camera, the tracking's camera; then selecting or adding other objects no longer swaps the view to
    // another camera (#166). .tlend v100 "scenecam"
    char camera[TL_NAME_LEN];
    // Pipeline (pipeline.h): the files this one links (by department) and its linked objects with their overrides;
    // NULL without any
    struct PipelineData* pipe;
    // The Simulation workspace (simnodes.h): the scene's simulation node tree, NULL until used. Its nodes keep the
    // simulation objects (domains, emitters, fields...) in step; what was synced is runtime (simnodes.c).
    struct NodeTree* sim_tree;
    // The Crowd workspace (crowd.h): the scene's crowd node tree, NULL until used. The crowds it makes are runtime
    // (crowd_sim.c: their frames and the pose caches of the agent types).
    struct NodeTree* crowd_tree;
    // Motion tracking (movieclip.h): the movie clips with their trackers, lens and reconstructions; NULL until used
    struct TrackingData* tracking;
    // Render layers (render_layers.h): the view layers and their pass settings; NULL until used
    struct ViewLayers* view_layers;
    struct ShotList* shots; // P4: the cut list (shots.h), NULL: none (the scene has one camera, as always)
    struct TakeList* takes; // I37: the takes (takes.h), NULL: none
    struct Drawover* drawover; // AN-D: the 2D drawings over the view by frame (drawover.h), NULL: none
    struct MocapTakeRefs* mocap_takes; // MC1: the mocap takes the scene uses (mocap_take.h: their .tlmocap files), NULL: none
    // Rotoscoping (mask.h): the masks (Blender's bpy.data.masks) with their layers, splines, tracks and mattes; NULL
    // until used
    struct MaskSet* masks;
    // Geometry Nodes (geonodes.h, plan item M2): the node groups of type GEOMETRY (Blender's node_groups), NULL until used
    struct GeoGroups* geo_groups;
    // The shader node groups (shgroup.h; owned, NULL: none): the materials' and the World's trees hold their instances
    struct ShGroups* sh_groups;
    // Texture graphs (texgraph.h, plan item I33): the named graphs of procedural textures, NULL until used
    struct TexGraphs* tex_graphs;
    RainSettings rain;    // the rain (rain.h): settings only (its maps are runtime); enabled false: none
    struct HistorySet* history; // construction history of the meshes (history.h, plan item MI29), NULL: none
    struct UsdLink* usd_link;   // the USD stage the scene came from, edited in layers (usd_layers.h, P6), NULL: none
    // Scenes (scene_set.h): the other scenes of the file, parked, owned by the live scene; NULL: the file has one scene.
    // A parked scene never has one.
    struct SceneSet* scenes;
    // Scenes shown inside this one (scene_embed.h: instance, background, overlay, shadow catcher, portal); NULL: none.
    // One of the scene's own settings (scene_settings_swap).
    struct SceneEmbeds* embeds;
    struct EmbedRuntime* embed_rt; // runtime of the embeds (what they show now); not saved, not undone
} Scene;

void render_settings_default(RenderSettings* r);

const char* primitive_name(PrimitiveType type);
// Geometry of a primitive (Blender's defaults, with UVs) into an empty mesh, rebuilt.
void mesh_build_primitive(Mesh* m, PrimitiveType type);
// The parameters of a primitive (Maya's polyCylinder inputs; plan item MI29, the construction history's generator).
// prim_params_default gives the values mesh_build_primitive uses, so both build the same mesh bit for bit.
typedef struct PrimParams {
    float size;          // plane and cube: the edge length (2)
    float radius;        // spheres, cylinder, cone; the torus's major radius (1)
    float depth;         // cylinder and cone: the height (2)
    float minor_radius;  // torus (0.25)
    int segments;        // UV sphere, cylinder, cone: around (32); torus: major segments (48)
    int rings;           // UV sphere (16); torus: minor segments (12)
    int subdivisions;    // ico sphere: split passes (1)
} PrimParams;
void prim_params_default(PrimitiveType type, PrimParams* p);
void prim_params_clamp(PrimitiveType type, PrimParams* p); // into the ranges the builders take
void mesh_build_primitive_params(Mesh* m, PrimitiveType type, const PrimParams* p);

// The scene's view settings an undo step keeps (app.c's UndoState, beside WorldRenderState, which has the exposure): the
// scene camera, Color Management's view transform and look, and the Render and Output properties' resolution, sampling,
// light paths, denoiser, film and motion blur (the ones the panels push an undo step for and the MCP's set_data writes),
// so their undo takes them back. Plain data.
typedef struct SceneViewState {
    char camera[TL_NAME_LEN]; // Scene.camera
    int view_transform, look; // RenderSettings
    RenderSettings render;    // only the fields scene_view_restore names are put back
} SceneViewState;
void scene_view_capture(SceneViewState* out, const Scene* s);
void scene_view_restore(Scene* s, const SceneViewState* st); // the other settings stay

// A new scene. The struct must not own arrays (a cleared or zeroed scene).
void scene_init_empty(Scene* s);
void scene_init_default(Scene* s); // Blender's startup scene: cube, camera, light
// Frees every CPU-side mesh and the arrays, leaving an empty scene. GPU buffers must already be released.
void scene_clear(Scene* s);
// The rotoscoping masks (mask.h): made on first use (NULL without memory); freed
struct MaskSet* scene_masks(Scene* s);
void scene_masks_free(Scene* s);

int scene_alloc_mesh(Scene* s); // returns a reset mesh slot, -1 without memory
// Room for count objects / mesh slots / materials in all. The arrays may move: take pointers into them again after.
// False without memory.
bool scene_reserve_objects(Scene* s, int count);
bool scene_reserve_meshes(Scene* s, int count);
bool scene_reserve_materials(Scene* s, int count);
int scene_add_primitive(Scene* s, PrimitiveType type, vec3 at);
int scene_add_uv_sphere(Scene* s, int segments, int rings, float radius, vec3 at);
int scene_add_camera(Scene* s, vec3 at, vec3 rot);
// The scene camera's object (Scene.camera, a camera not hidden from the render), -1 when unset or gone
int scene_camera_object(const Scene* s);
void scene_set_camera(Scene* s, int object); // object -1: none
// Focus distance (m) of a camera: along its view axis to its focus object (Cycles' blender_camera_focal_distance),
// else its focus distance.
float scene_camera_focus(const Scene* s, const Object* cam);
int scene_add_light(Scene* s, vec3 at);
// Light of a type with Blender's defaults for it (Tlender's 1000 W for point, spot and area).
int scene_add_light_type(Scene* s, vec3 at, int type);
// New object named after base_name (made unique; NULL leaves the name empty for the caller, as files do). NULL
// without memory.
Object* scene_new_object(Scene* s, ObjectType type, const char* base_name, vec3 at);
// Renames an object; a name another object has becomes the lowest free "name.NNN", like Blender.
void scene_rename_object(Scene* s, int index, const char* name);

// The names new objects get: Blender's ("Cube", "Cube.001") or Maya's ("pCube1", "pCube2", "locator1", "group1"). A
// program-wide choice made by the interface profile; nothing in a file depends on it.
enum { SCENE_NAMES_BLENDER = 0, SCENE_NAMES_MAYA };
void scene_set_name_style(int style);
int scene_name_style(void);
// A free name from a base one ("Group" -> "Group", "Group.001"; in Maya's style "group1", "group2"). out: TL_NAME_LEN.
void scene_unique_object_name(const Scene* s, const char* base, char* out);
void scene_select_only(Scene* s, int index);
void scene_deselect_all(Scene* s);
void scene_select_all(Scene* s);
int scene_selected_count(const Scene* s);

// Removes selected objects. Meshes left without users are returned (their data is still present).
int scene_delete_selected(Scene* s, int* freed_meshes, int max_freed);
// Duplicates selected objects (with a copy of their mesh data) and selects the copies.
int scene_duplicate_selected(Scene* s);
// linked (Alt+D, Blender's Duplicate Linked): the copies share the mesh, armature and actions of their original.
int scene_duplicate_selected_ex(Scene* s, bool linked);

// World matrix: the local transform under the parent's (parent_mat, as of the last scene_update_world).
mat4 object_matrix(const Object* o);
mat4 object_local_matrix(const Object* o);
vec3 object_world_pos(const Object* o);
// Sets loc/rot/scale so the world matrix becomes world (under the current parent).
void object_set_world_matrix(Object* o, mat4 world);
void object_world_bounds(const Scene* s, const Object* o, vec3* bmin, vec3* bmax);

// --- Hierarchy -------------------------------------------------------------------------------------------------------
// Parent matrices of every object, parents first (O(objects), skipped when nothing is parented), after the armature
// poses. Call after changing transforms, poses or the hierarchy; object_matrix reads the result.
void scene_update_world(Scene* s);
// Pose, parents and the Armature modifier deformations (redone only when their inputs change). The mesh of
// skip_deform (an object in Edit Mode, -1) shows undeformed, as in Blender.
void scene_evaluate(Scene* s, int skip_deform);
bool scene_is_ancestor(const Scene* s, int ancestor, int child);
// Ctrl+P: child follows parent (a bone of it with PARENT_BONE). PARENT_SET_OBJECT keeps the local transform and
// stores the parent's inverse, so the child stays (Blender's "Object"); KEEP first applies a previous parent
// ("Object (Keep Transform)"); NO_INVERSE stores none, so the local transform becomes relative to the parent and the
// child moves ("Object (Without Inverse)"). False when it would make a cycle.
typedef enum ParentSetMode { PARENT_SET_OBJECT = 0, PARENT_SET_KEEP, PARENT_SET_NO_INVERSE } ParentSetMode;
bool scene_set_parent(Scene* s, int child, int parent, int type, const char* bone, int mode);
// Alt+P: keep_transform applies the parent's transform to the object (Clear and Keep Transformation).
void scene_clear_parent(Scene* s, int child, bool keep_transform);
void scene_clear_parent_inverse(Scene* s, int child); // keeps the parent, drops the inverse (the child moves)
// Matrix the parent gives a child of that type (world of the parent, or of the bone's tail).
mat4 scene_parent_world(const Scene* s, const Object* child);
// The mesh drawn and rendered for an object: the Armature modifier's result, or its mesh. NULL for other types.
// With gpu_skinning the deformed vertices are computed here when they are behind (in threads, once per deformation).
const Mesh* object_eval_mesh(const Scene* s, const Object* o);
// The mesh's deformed copy with its topology (copied again only when it changed); false without memory. For the
// modifiers that fill it (scene_evaluate, the Mesh Sequence Cache).
bool scene_deformed_topology(Mesh* m);
// The deformation of a mesh object's mesh is waiting for object_eval_mesh (the viewport draws it from the GPU).
bool object_deform_pending(const Scene* s, const Object* o);
// Armature of an armature object, or the one deforming a mesh object (its modifier), or NULL.
Armature* object_armature(Scene* s, const Object* o);
const Armature* object_armature_c(const Scene* s, const Object* o);
// Deforming armature object of a mesh object (Armature modifier), -1.
int object_deform_armature(const Scene* s, const Object* o);

// --- Armatures -------------------------------------------------------------------------------------------------------
bool scene_reserve_armatures(Scene* s, int count);
int scene_alloc_armature(Scene* s); // a reset armature slot, -1 without memory
// Blender's Add > Armature: one bone, head at the object origin, tail 1 m up its Z axis.
int scene_add_armature(Scene* s, vec3 at);
int scene_add_empty(Scene* s, vec3 at);

// --- Curves (curve.h) ------------------------------------------------------------------------------------------------
// Blender's Add > Curve primitives, with its defaults (3D, resolution 12, Minimum twist).
typedef enum CurvePrimitive {
    CURVE_PRIM_BEZIER = 0, // Bezier curve: two aligned points
    CURVE_PRIM_CIRCLE,     // Bezier circle: four auto points, cyclic
    CURVE_PRIM_NURBS,      // NURBS curve: four points, order 4
    CURVE_PRIM_NURBS_CIRCLE, // NURBS circle: eight weighted points, order 3, cyclic, Bezier and endpoint knots
    CURVE_PRIM_PATH,       // Path: a five point NURBS, order 5, endpoint
    CURVE_PRIM_COUNT
} CurvePrimitive;
const char* curve_primitive_name(int prim); // msgid of the menu item
// The data of a primitive (points in the curve's space, selected) into an empty curve.
void curve_build_primitive(Curve* cu, int prim);
bool scene_reserve_curves(Scene* s, int count);
int scene_alloc_curve(Scene* s); // a reset curve slot, -1 without memory
// Adds a curve object (its curve and the mesh slot of its evaluation); returns its index, -1 without memory.
int scene_add_curve(Scene* s, int prim, vec3 at);
// A curve object for a curve slot (files, conversions): the object with its evaluated mesh slot, or NULL.
Object* scene_new_curve_object(Scene* s, int curve, const char* base_name, vec3 at);
// The curve of a curve object, NULL for others.
Curve* object_curve(Scene* s, const Object* o);
const Curve* object_curve_c(const Scene* s, const Object* o);
// The object has a drawable / renderable mesh: a mesh object, or a curve object with its evaluated mesh.
static inline bool object_has_mesh(const Object* o) { return (o->type == OBJ_MESH || o->type == OBJ_CURVE) && o->mesh >= 0; }
// The objects whose materials come from slots (Object.mat_slots): meshes, curves, hair, volume and Grease Pencil objects.
static inline bool object_has_material_slots(const Object* o) {
    return o->type == OBJ_MESH || o->type == OBJ_CURVE || o->type == OBJ_HAIR || o->type == OBJ_VOLUME || o->type == OBJ_GPENCIL;
}
// Rebuilds the evaluated mesh of every curve object whose inputs changed (scene_evaluate calls it). The objects
// named as bevel / taper by a curve are found by name.
void scene_update_curves(Scene* s);
// Convert > Mesh: the curve objects selected become mesh objects with their evaluated mesh; Convert > Curve: the
// selected mesh objects with loose or boundary edges become Poly curves. Return how many were converted.
int scene_convert_curves_to_mesh(Scene* s);
int scene_convert_meshes_to_curve(Scene* s);

// --- Hair (hair.h, hair_scene.c) ----------------------------------------------------------------------------------
bool scene_reserve_hairs(Scene* s, int count);
int scene_alloc_hair(Scene* s); // a reset hair slot, -1 without memory
// Add > Hair: a hair object on the mesh object `surface` (a child of it, in its space) with a preset (HairPreset;
// Scatter also takes the selected objects but the surface as its instances). Returns the object, -1.
int scene_add_hair(Scene* s, int surface, int preset);
Hair* object_hair(Scene* s, const Object* o); // NULL for other types
const Hair* object_hair_c(const Scene* s, const Object* o);
// The hair objects brought up to date (children tables, dynamics at the current frame); scene_evaluate calls it.
void scene_evaluate_hair(Scene* s);
// The surface mesh of a hair at rest and its deformed vertex positions now (NULL: at rest; computed on the CPU
// when the GPU skinning left them for later). NULL without a surface.
const Mesh* hair_rest_mesh(const Scene* s, const Hair* h, const vec3** def, mat4* world);
// The hair's surface object so posed, in its rest mesh's topology (what the roots sit on), NULL when it rests: its
// evaluated mesh when that keeps the topology; when its modifier stack changes it (a Subdivision before the Armature,
// as a .blend's hands have) the rest mesh through the object's shape keys and Armature, cached in the hair's runtime.
// key (optional): changes when the positions do.
const vec3* hair_surface_def(const Scene* s, const Hair* h, const Object* so, uint64_t* key);
// Bounds of a hair object in its space (the guides, and the surface grown by the strands' length).
void hair_object_bounds(const Scene* s, const Object* o, vec3* lo, vec3* hi);

typedef struct SceneStats {
    int objects, selected;
    uint32_t verts, edges, faces, tris;
} SceneStats;
SceneStats scene_stats(const Scene* s);

// Ray against an object's mesh. Returns the hit distance along the world ray or -1.
float object_ray_hit(const Scene* s, const Object* o, vec3 ray_o, vec3 ray_d, uint32_t* face);

// Materials: adds Blender's default material (Principled BSDF) with a unique name; -1 when full.
int scene_add_material(Scene* s, const char* base_name);
// Copy of a material with a unique name (Blender's "new material" while one is assigned); -1 when full.
int scene_copy_material(Scene* s, int src);
// Puts a material in the object's active slot (creating the first slot if needed).
void object_set_material(Object* o, int material);
// Material of a slot (-1: empty slot or no slots).
int object_material(const Object* o, int slot);
bool object_add_slot(Object* o);            // new empty slot, made active
void object_remove_slot(Object* o, Mesh* m); // removes the active slot (faces of later slots move down)
int object_active_material(const Scene* s, const Object* o); // material of the active slot, -1 if none
// Every material slot of the object holds a volume-only material (material_volume_only).
bool object_volume_only(const Scene* s, const Object* o);
// The object's first slot material with a volume, -1 if none.
int object_volume_material(const Scene* s, const Object* o);

// --- Reference images (refimage.h, refimage_scene.c) ---------------------------------------------------------------
typedef enum EmptyDisplay { EMPTY_DISPLAY_AXES = 0, EMPTY_DISPLAY_IMAGE = 1 } EmptyDisplay;
bool object_is_image_empty(const Object* o);
// The reference slots an object has (an image empty 1, a camera TL_REF_IMAGES, else 0) and whether one shows (an
// image set; a camera's switched on).
int scene_ref_slots(const Object* o);
bool scene_ref_active(const Object* o, int slot);
// The animated kind of a reference's image (its image of the list decides; a movie file without one is a movie).
int scene_ref_kind(const Scene* s, const char* path);
// What a reference shows now (refimage_texture), NULL without an image.
const TlImage* scene_ref_texture(const Scene* s, const Object* o, int slot);
// The frames of every animated reference at the scene frame (refimage_update_one per reference).
bool scene_refimages_update(const Scene* s, int frame, bool wait, int prefetch);
// What the app does every UI frame: the references show exactly the scene frame (waiting for its decode when it is not
// cached, so a camera background does not show another frame than the camera's), the next frames read ahead (a second
// of them while playing, a few while scrubbing). The wait is one scene frame at most: *late (may be NULL) gets the
// references whose decoder did not make it, still on the frame they had.
bool scene_refimages_follow(const Scene* s, int frame, bool playing, int* late);
// The same; cameras false: the cameras' backgrounds are left as they are (no view shows them: their movies are not
// decoded nor waited for, which held each frame of the playback up to a scene frame).
bool scene_refimages_follow_ex(const Scene* s, int frame, bool playing, bool cameras, int* late);
// A camera background's lens when it shows undistorted (REF_UNDISTORT and a movie clip of the same file); false else.
bool scene_ref_lens(const Scene* s, const Object* o, int slot, RefLens* out);
// Puts an image in a reference (opened in the image list as a movie or sequence when it is one; the reference takes
// its frames). "" clears it.
void scene_ref_set_image(Scene* s, Object* o, int slot, const char* path);
// Blender's Add > Image > Reference / Background: an image empty (size 5) at `at` with the rotation (the view's).
int scene_add_image_empty(Scene* s, const char* path, vec3 at, vec3 rot, bool background);
// A camera's background images: Add Image (the first free slot, -1 when full), Remove (the next ones move up), count.
int camera_ref_add(Object* cam);
void camera_ref_remove(Object* cam, int slot);
int camera_ref_count(const Object* cam);
// An image empty's quad in the world (its image's aspect, size and offset).
void scene_image_empty_corners(const Scene* s, const Object* o, vec3 out[4]);
