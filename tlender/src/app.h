// Application state shared by the main loop, input handling and the UI.
#pragma once
#include <stdbool.h>

#include "anim.h"
#include "view_history.h"
#include "anim_mirror.h"
#include "easy_flow.h"
#include "gpu_render.h"
#include "hair_sculpt.h"
#include "i18n.h"
#include "prefs.h"
#include "render.h"
#include "render_view.h"
#include "rt_engine.h"
#include "renderer.h"
#include "viewport_hash.h"
#include "scene.h"
#include "screen.h"
#include "workspace.h"
#include "uv.h"
#include "view3d.h"
#include "viewport_denoise.h"
#include "vkctx.h"
#include "vpaint.h"
#include "wpaint.h"
#include "xform.h"
#include "playblast.h"

struct GLFWwindow;

#define TL_UNDO_MAX 257 // states: up to 256 steps (Preferences) + the original
#define TL_PATH_MAX 1024

typedef struct UndoState UndoState;

typedef enum PendingAction {
    PENDING_NONE = 0, PENDING_NEW, PENDING_OPEN, PENDING_QUIT, PENDING_RECOVER,
    PENDING_OPEN_PATH, // a given file (the recent files: app_open_path_request)
    PENDING_NEW_2D,    // the splash's New File > 2D Animation (gpencil_ux.h); the tab is WS_ANIM2D
} PendingAction;

// Viewport shading (ViewportShading): overlay.h.
// Ctrl+P (the parent is the active object) and Alt+P.
typedef enum ParentOp {
    PARENT_OP_OBJECT = 0,   // Object
    PARENT_OP_KEEP,         // Object (Keep Transform)
    PARENT_OP_NO_INVERSE,   // Object (Without Inverse)
    PARENT_OP_BONE,         // Bone: the active bone of the armature
    PARENT_OP_ARM_NAME,     // Armature Deform: With Empty Groups
    PARENT_OP_ARM_ENVELOPE, // Armature Deform: With Envelope Weights
    PARENT_OP_ARM_AUTO,     // Armature Deform: With Automatic Weights
    PARENT_OP_ARM_VOXEL,    // Armature Deform: with the Geodesic Voxel Bind (I19; skin_layers.h)
    PARENT_OP_COUNT
} ParentOp;
typedef enum ParentClearOp { PARENT_CLEAR = 0, PARENT_CLEAR_KEEP, PARENT_CLEAR_INVERSE } ParentClearOp;

typedef struct ViewportRender {
    GpuRenderJob* gpu;
    RenderJob* cpu;
    uint64_t scene_hash; // scene of the running job (objects, meshes, materials, settings); 0 = none yet
    uint64_t view_hash;  // its view (camera, size) and sample limit
    RenderCamera cam;    // the view at the job's full resolution
    int divider;         // pixel size of the current pass: coarse after a change, then halved down to 1
    double sample_cost;  // learned GPU seconds per pixel and sample, and CPU seconds per pixel to show an image:
    double show_cost;    // they choose the first pixel size so navigation keeps the frame rate
    RenderTexture tex;
    float* color;
    uint8_t* rgba;
    size_t pixels;
    int w, h;            // image in the texture (its top-left corner)
    int shown_samples;   // of the current pass
    int image_samples;   // of the image on screen (it may come from the previous pass)
    double last_upload;
    ColorView shown_view; // display settings of the shown image: changing them only re-tonemaps it
    bool shown;          // the texture holds an image (it stays up until the next pass has one)
    char error[192];
    // the Real-Time engine (rt_engine.h): its view, the ImGui texture of its display image (recreated with it)
    struct RtView* rt;
    VkDescriptorSet rt_set;
    uint32_t rt_serial;
    struct DlssRt* dlss_rt; // DLSS in place of its TSR (or of its denoiser and TSR): Render > DLSS > Viewport (dlss_rt.h)
    int dlss_rt_mode, dlss_rt_q;
    VkDevice dlss_rt_dev;
    uint64_t rt_geo_hash; // the scene without the meshes' transforms: equal, a move only refits (rt_view_update_transforms)
    int rt_mb_frame;      // the scene frame its last image showed (the motion blur's velocities: R2), INT32_MIN: none
    bool rt_mb_init;
    // DLSS on the path tracers (dlss_view.h): the view, the ImGui texture of its display image, the output size, the
    // samples and the view transform of the image shown, and whether the next frame drops the history
    struct DlssView* dlss;
    VkDescriptorSet dlss_set;
    uint32_t dlss_serial;
    int dlss_out_w, dlss_out_h;
    ColorView dlss_view;
    RenderCamera dlss_cam; // the pass's camera (DLSS's input size)
    // Open Image Denoise while it renders (viewport_denoise.h: the path tracers without DLSS): the job, the guides read
    // with the image, and whether the image on screen is denoised
    ViewportDenoise vden;
    float* den_albedo;
    float* den_normal;
    size_t den_px;
    bool den_shown;
    bool den_wanted; // OIDN was asked for at the last tick (a change reads the image again)
    bool dlss_reset;
    double dlss_last;
    RtSyncInfo rt_sync;   // what the last change of the scene did (rt_view_sync: in place or a conversion)
    // Light channels (app_lighting.c): the image as rendered (base), the channels' means, what they hold and the mix
    // shown (color = the mix of base and channels with these factors)
    float* base;
    float* channels;
    size_t base_cap, channel_cap; // floats allocated
    int nch;
    LightAovMap aov;
    float mix_k[TL_MAX_LIGHT_GROUPS][3], mix_rest;
    double last_channels; // when the channels were last read (they are read less often than the image)
    // TLENDER_VIEWPORT_LOG (viewport_hash.h): the scene's parts the job started from, its restarts, the last state line
    VpHash log_hash;
    int log_restarts;
    double log_t, log_pass_t;
    double scene_t; // when the job last restarted for the scene (vp_hold_scene_restart)
    // Fluidity (viewport_hash.h: vp_update_kind, vp_hold_rebuild): the scene's parts the job has, what its last full
    // build cost and when it ended (a change that needs another one waits while the user drags), and the patches
    uint64_t parts[VPH_COUNT];
    double build_cost, build_end;
    int patches, rebuilds;
} ViewportRender;

#define TL_MAX_VIEW3D 32 // 3D viewport areas across the workspace tabs (and floating windows)

typedef struct Area3D {
    bool used;
    int area_id;
    View3D view;        // out of date while it is the active view (app->view holds it then)
    ViewportRender vpr; // its Rendered shading
} Area3D;

#define TL_MAX_FLOATS 8 // floating windows
#define TL_FLOAT_ID_BASE 900000000 // far above the tabs' area ids (1000 per tab, new ones as tabs are made)

// A floating window (Blender's Window > New Window, inside the main window): any editor, moved and resized freely,
// over the areas. Its editor draws in the content rectangle; a 3D viewport there keeps its own view (Area3D).
typedef struct FloatWindow {
    bool used;
    int area_id;            // the editor's area id, TL_FLOAT_ID_BASE and up (no workspace uses those)
    int editor;             // EditorType
    float x, y, w, h;       // the window, as ImGui placed it last frame (UI pixels)
    float cx, cy, cw, ch;   // its content: where the editor draws
    bool placed;            // the first position was given (then the user moves it)
    bool raise;             // bring to the front on the next frame (F1 on an open manual)
} FloatWindow;

// What F2 renames (Blender's Rename Active Item).
typedef enum RenameKind { RENAME_NONE = 0, RENAME_OBJECT, RENAME_BONE, RENAME_NODE, RENAME_COLLECTION } RenameKind;
typedef struct RenameTarget {
    int kind;            // RenameKind
    int index;           // object, bone or node
    Armature* armature;  // RENAME_BONE
    int material;        // RENAME_NODE: the material whose tree holds the node (RENAME_WORLD_TREE: the World's)
    char name[64];       // current name
} RenameTarget;
#define RENAME_WORLD_TREE (-2)
#define RENAME_COMP_TREE (-3) // RenameTarget.material of a node of the scene's compositing tree
#define RENAME_SIM_TREE (-4)  // RenameTarget.material of a node of the scene's simulation nodes (simnodes.h)
#define RENAME_CROWD_TREE (-5) // RenameTarget.material of a node of the scene's crowd nodes (crowd.h)
#define RENAME_TEX_TREE (-7)   // RenameTarget.material of a node of the active texture graph (texgraph.h)
#define RENAME_GEO_TREE (-6)   // RenameTarget.material of a node of the edited geometry node group (geonodes.h)

#define TL_MAX_WEIGHT_TASKS 8
#define TL_MAX_EDIT_OBJECTS 64 // objects in Edit Mode at once

// Automatic weights running in the background (Ctrl+P > With Automatic Weights on a mesh that takes a while): the
// corner notice shows them; they fill the mesh's groups when done, unless the mesh changed meanwhile.
typedef struct WeightTask {
    WeightJob* job;      // NULL: free slot
    int mesh;            // the mesh being weighted (its index in Scene.meshes)
    uint32_t mesh_rev;   // its revision at the start: edited geometry discards the result
    char name[64];       // its object, for the notice
    double start;
    int task;            // its entry in the task registry (tasks.h): progress and the cancel button
} WeightTask;

typedef struct App {
    struct GLFWwindow* window;
    VkCtx vk;
    Renderer renderer;
    Scene scene;
    View3D view;

    float ui_scale;
    float fps;
    bool quit_requested;
    bool open_add_menu; // Shift+A: open the Add popup at the mouse
    bool open_about;
    bool open_render_anim_confirm; // Render > Render Animation from the menu: says what will be written first (ui.c)
    bool show_demo;
    char status[192];
    double status_until;
    // The save notice (#165): a pill at the bottom of the window after Ctrl+S / Save As (ui_save_toast.c)
    char save_toast[192];
    double save_toast_at; // glfwGetTime() of the save; 0 = none
    bool save_toast_error;

    // Interaction mode of edit_object (the edited mesh or armature, the posed armature, the painted mesh)
    int mode;            // ObjectMode
    int edit_object;     // -1 in Object Mode
    int mode_return;     // where Tab leaves Edit Mode to: Object, or Pose for an armature entered from Pose Mode
    // Edit Mode with several objects (Blender 2.8+'s multi-object editing): every object in the mode, edit_object (the
    // active one) among them; the other modes have one. Object.in_edit mirrors the list (renderer, scene_evaluate).
    int edit_objects[TL_MAX_EDIT_OBJECTS];
    int edit_count;
    // EDIT_EACH (app_edit_each_*): a loop over edit_objects in progress, its undo step pushed once at the end
    int each_depth;
    char each_undo[48];
    bool each_undo_pending;
    int gesture_depth; // app_undo_gesture_begin / _end open: undo_push holds its steps (one step for the gesture)
    SelectMode select_mode;
    bool open_parent_menu, open_clear_parent_menu; // Ctrl+P / Alt+P popups
    bool open_apply_menu;                          // Ctrl+A: Blender's Apply menu (Object Mode)
    // Affect Only Origins (Object Mode): G / R / S and the manipulator move the origin and leave the mesh where it is.
    // origin_before: the selected objects' local matrices when the transform began (malloc, origin_count of them).
    bool affect_origins;
    bool autokey_profile_available; // the profile's auto-keying: only the channels with a curve (Maya's Auto Key)
    bool outliner_flat; // the profile's Outliner without collections (object_outliner_flat)
    bool attr_editor;   // the profile's Attribute Editor: Properties as tabs per node (attr_editor.h; Maya's)
    bool hypershade;    // the profile's Hypershade: the Shader Editor with a materials browser (ui_hypershade.c; Maya's)
    int menu_set; // the active menu set of the profile's menu bar (ui_menus.h)
    // The 3D view's own undo (view_history.h; Maya's [ and ]) and the last command run from a menu, the search or a
    // strip ("a <ACTION_ID>" or "i <root|sub|item>"), for Repeat Last
    ViewHistory view_hist;
    char last_command[340];
    bool parent_direct; // the profile's behavior: P parents at once (Maya)
    bool component_direct, pose_direct; // the profile's behaviors: F9 / F10 / F11 and bones straight from Object Mode
    struct OriginBefore* origin_before;
    int origin_count;
    // Affect Only Pivots (MI31, Maya's edit pivot without moving the origin): G / R / S move the selected objects'
    // rotate and scale pivots; the objects stay. pivot_before: their transforms when the transform began.
    bool affect_pivots;
    struct PivotBefore* pivot_before;
    int pivot_count;
    // Construction history (MI29, history.h): new primitives get a generator node and the Edit Mode operators nodes
    // while on (Maya's status line toggle); off by default. show_history: its window (ui_object_history.c).
    bool construction_history, show_history;
    bool open_rename;    // F2: the rename popup at the mouse
    bool open_snap_menu; // Shift+S: Blender's Snap menu (3D cursor and selection)
    bool open_pivot_menu;  // . : Blender's Pivot Point pie (a menu at the mouse)
    bool open_orient_menu; // , : Blender's Transform Orientation pie
    bool open_edge_menu; // Ctrl+E: Edge menu (seams)
    bool open_uv_menu;   // U: the UV menu (unwrap) at the mouse
    bool open_key_menu;  // K: Insert Keyframe menu (channels)
    RenameTarget rename; // what it renames (chosen when it opens)
    bool outliner_coll_focus; // the Outliner's last clicked row was a collection (F2 there renames it)

    // Weight Paint: the brush (a tool setting, not saved) and the stroke in progress
    WPaintBrush brush;
    WPaintStroke stroke;
    VPaintBrush vbrush;  // Vertex Paint (vpaint.h)
    struct GpDrawApp* gp_draw; // Grease Pencil Draw Mode's session (gpencil_draw.h), NULL until used
    VPaintStroke vstroke;
    // Hair Sculpt Mode (app_hair.c): a brush of each kind (tool settings, not saved), the one in use and the stroke
    HairBrush hair_brushes[HBRUSH_COUNT];
    int hair_brush;
    bool hair_symmetry_x;
    bool hair_stroke;    // the left button is down on the surface
    float hair_last_x, hair_last_y;
    uint32_t hair_seed;
    int hair_stroke_changes; // HairDabResult bits of the stroke so far
    WeightTask weight_tasks[TL_MAX_WEIGHT_TASKS];
    // Background work (tasks.h) and blocking work run between frames with a progress bar (app_busy.c)
    struct AppDeferred {
        void (*fn)(struct App* app, void* user);
        void* user;
    } deferred[8];
    int deferred_count;
    bool busy;             // a blocking task runs: frames drawn by its pump, input blocked
    int busy_task;
    double busy_last_frame;
    int pipe_task;         // GPU kernels compiling (gpu_device_pipelines_progress)
    GpuKernelsBar pipe_bar; // ...its bar's state (gpu_kernels_progress)
    int prepass_task;      // Render X irradiance cache of the render in progress
    int denoise_task;      // the denoiser starting up / running on the render
    bool render_start_queued; // F12 asked inside a frame: the job starts between frames (app_render_start)
    float vgroup_weight; // Vertex Groups panel: weight the Assign button gives (Blender's default 1)
    float shade_angle;   // Shade Auto Smooth / Smooth by Angle: the angle (degrees, Blender's 30)
    // UV operators (U menu, UV Editor): their settings for the session (not saved), and the UV Editor's state
    UvUnwrapOptions uv_unwrap;
    bool uv_live_unwrap; // UV Editor > UV > Live Unwrap: moving a pinned UV flattens its island again as it moves (M7d)
    UvAutoOptions uv_auto;
    float uv_smart_angle, uv_smart_margin, uv_cube_size;
    int uv_select_mode;      // UvSelectMode (uv_edit.h)
    // Edit Mode of curves (app_curve.c): overlay options (Blender's defaults: handles of the selected points, no
    // normals) and the Ctrl+T / Alt+S modals (the tilt or radius of every point at the start)
    int curve_handles;
    bool curve_normals;
    float curve_normal_size;
    int curve_modal;         // 0 none, 1 tilt, 2 radius
    float curve_modal_x, curve_modal_y, curve_modal_cx, curve_modal_cy;
    float* curve_modal_saved;
    int curve_modal_count;
    bool open_curve_delete_menu, open_curve_handle_menu, open_curve_type_menu;
    int uv_pivot;            // PivotPoint of the UV Editor (Blender's: Bounding Box Center, Median, Individual Origins)
    int uv_stretch;          // UV Editor Display Stretch: 0 off, 1 area, 2 angle
    int uv_background;       // UV Editor background: 0 none, 1 the material slot's image, 2 the UV grid, 3 uv_image
    char uv_image[TL_IMAGE_PATH_LEN]; // the image chosen in the UV Editor (pinned, as in Blender: it stays when the
                                      // object changes)
    int uv_tile_grid[2];     // UV Editor Overlays > UDIM Grid: columns (1-10) and rows (1-100) drawn without a UDIM image
    int uv_pack_to;          // Pack Islands into: 0 the closest UDIM tile, 1 the active tile (Blender's Pack to)
    bool uv_editor_hovered;  // set by the UI each frame
    int brush_modal;     // F / Shift+F: 1 radius, 2 strength, 0 none
    float brush_modal_x, brush_modal_start;
    // Ctrl+Alt+S (Pose, armature Edit Mode): the B-Bone display size of the selected bones follows the mouse
    bool bbone_size_modal;
    float bbone_size_cx, bbone_size_cy, bbone_size_d0;
    float* bbone_size_start; // x, z of each bone at the start

    // Modal transform (G/R/S) state: what it moves, saved at the start (xform.h)
    Xform xform;
    // Edit Mode of a mesh: the active element (the last clicked; XformActiveKind), for the Active Element pivot
    int edit_active_kind;
    uint32_t edit_active;
    char xform_label[48];
    bool xform_push_on_cancel; // extrusion keeps its new geometry even if the move is cancelled
    // The camera the view looks through, moved by G or turned by R (Blender's CTX_CAMERA): its object as it was at the
    // start (the motion is measured in that view: the view follows the camera while it moves). -1: not that case.
    int xform_cam;
    Object xform_cam_start;
    bool xform_release_confirm; // the transform just begun ends when the left button is released (tool gizmos)

    // Walk navigation (Shift+`, Blender's Walk): mouse look, WASD / Q E / Space; the view before it, for cancel
    bool walking;
    View3D walk_saved;
    float walk_speed;    // m/s (Blender's 2.5), the mouse wheel changes it
    bool walk_request;   // View > Walk Navigation: starts next frame
    // Started looking through the camera: the walk moves the camera object (as in Blender), put back on cancel
    int walk_camera;     // object index, -1: the walk moves the view only
    vec3 walk_cam_loc, walk_cam_rot, walk_cam_scale;

    // Box selection with the left mouse button
    bool lmb_pending;
    bool box_active;
    float box_x0, box_y0;
    // Circle selection (C, input.c): on until right click / Esc; stroke 1 selects, 2 deselects; radius in unscaled px
    // B and the lasso (Blender's view3d.select_box / select_lasso as modal tools): the next left drag draws the box or
    // the lasso and selects (Shift adds, Ctrl removes); the right button or Esc gives up. One selection, then off.
    bool box_modal, lasso_modal;
#define APP_LASSO_MAX 1024
    float (*lasso_pts)[2]; // the lasso being drawn (screen pixels), APP_LASSO_MAX points
    int lasso_n;
    bool lasso_rmb; // the lasso is being drawn with Ctrl + the right button held (Blender's), not by the modal tool
    bool circle_on;
    int circle_stroke;
    float circle_r;
    uint64_t circle_bones0; // the bones' selection when the stroke began (one undo step when it changes)

    // File
    char filepath[TL_PATH_MAX];
    bool modified;
    PendingAction pending;
    bool open_unsaved_prompt;
    char window_title[TL_PATH_MAX + 32];

    // Undo: states after each step; undo_pos is the current one.
    UndoState* undo[TL_UNDO_MAX];
    int undo_count;
    int undo_pos;
    double undo_ms_restore, undo_ms_eval; // the last undo_apply: restoring the step, evaluating the scene (the log)
    double scene_switch_ms; // the last scene switch (app_scenes.c), measured
    double eval_ms_acc; // app_evaluate's time summed over frames (TLENDER_FRAME_LOG)
    // A frame was set since the last app_evaluate (app_set_frame: the poses and the transforms are at the new frame, the
    // deformations and modifier stacks not yet). The timeline scrubs from inside ui_draw, after the main loop's
    // app_evaluate: the loop evaluates again before the frame is drawn, so a bone's child and the meshes it deforms show
    // the same frame.
    bool eval_pending;

    // Final render (F12): CPU or GPU job, then optional denoising
    RenderJob* render_job;
    GpuRenderJob* gpu_job;
    struct RtJob* rt_job; // the Real-Time engine's final render (rt_engine.h)
    struct DlssRt* rt_job_dlss; // DLSS on that final render (Render > DLSS > Final render, dlss_rt.h)
    int rt_job_dlss_quality;    // the quality it was made with: the next F12 keeps the job and it while the settings are the same
    struct RtView* rt_keep; // keeps the Real-Time engine's scene between final renders (no Rendered viewport of it to lend one)
    GpuDevice gpu_dev;
    bool gpu_dev_ok;
    // The open scene's GPU kernels asked for ahead of F12 (app_kernels_prefetch_tick): after a file is opened, a new scene, a
    // .blend import, and when the engine or the device changes
    bool kernel_prefetch;
    bool kernels_warm_pending; // the start-up warm-up of the kernels, after the open scene asked for its own
    int kernel_prefetch_engine, kernel_prefetch_device;
    RenderStatus render_status;
    RenderTexture render_tex;
    float* render_color;    // current mean image (float3)
    float* render_albedo;   // denoiser guides
    float* render_normal;
    float* render_denoised;
    struct TemporalDenoise* tden; // Ctrl+F12's temporal denoise of the path tracers (denoise_temporal.h)
    int tden_frames;              // frames of Ctrl+F12 that went on from the last one's denoise (every engine; the smoke reads it)
    int tden_camera;              // the camera of its last frame (another one: a cut, the history starts over)
    float* tden_in;               // its work image (the stabilized frame before it goes into render_denoised)
    float* render_alpha;    // Film > Transparent: the alpha per pixel (1 without it); render_color is premultiplied
    size_t render_pixels;
    struct GpRenderTask* gp_task; // Grease Pencil of the frame being rendered, composed once (gpencil_render.h), NULL: none
    float* gp_rgb;                // the image with the strokes (w x h x 3)
    float* gp_alpha;              // its alpha
    size_t gp_pixels;             // their size (made once per size)
    bool gp_composed;             // gp_alpha is the shown one
    bool render_is_denoised;
    int render_engine;      // RenderEngine of the current render (shown in the render window)
    double render_denoise_time;
    bool render_denoise_dlss; // the final image was denoised by DLSS Ray Reconstruction (else OIDN)
    uint8_t* render_rgba;
    uint64_t render_serial; // bumped by every render start (the compositor knows a new render by it)
    struct AppComp* comp;   // the compositor's runtime (app_compositor.c), made on first use
    bool show_render;
    bool render_final_shown;
    // The denoiser runs on a thread (denoise.h): warmed up while a render with it runs, then the final image
    struct DenoiseJob* denoise_job;
    struct DenoiseJob* denoise_warm;
    bool render_final_read, render_denoise_done;
    double render_denoise_t0;
    double render_last_upload;
    ColorView render_shown_view;
    char render_path[TL_PATH_MAX];

    // Animation playback
    bool playing;
    double play_last_time;
    double play_accum;
    bool autokey;          // record button: transform edits insert keyframes
    bool autokey_available; // auto-keying keys only the channels that already have curves
    bool autokey_replace;  // auto-keying mode Replace: only keys already on the frame change (else Add & Replace)
    bool autokey_needed;   // auto-keying skips channels whose curve already has the value (Only Insert Needed)
    bool play_follow;      // Follow Current Frame: animation editors page along with the playhead
    bool timeline_hovered; // set by the UI, used by keyboard shortcuts
    int play_mode;         // PlayMode
    int play_dir;          // ping-pong: +1 / -1
    bool play_every_frame; // no frames skipped (slower than real time when the scene is heavy)
    float play_speed;      // 1 = real time
    // Animation editors: hovered this frame (their keymap contexts), view of the Dope Sheet / Graph Editor
    bool dopesheet_hovered, graph_hovered, animgraph_hovered, layers_hovered, picker_hovered;
    bool graph_only_selected;    // Graph Editor: curves of the selected objects / bones only
    // AnimGraph live preview: the object whose graph runs in real time (-1), recording its parameters as keys
    int ag_live_object;
    bool ag_record;
    int ag_editor_graph;         // graph shown when no object is active
    // Pose tools: Shift+E / Ctrl+E / Alt+E slider (breakdown, push, relax) and its start
    int pose_slider;             // PoseSlider
    float pose_slider_x0, pose_slider_factor;
    struct PoseSnapshot* pose_slider_saved;
    // Viewport overlays: onion skin (ghosts) and motion paths
    bool onion_on, onion_keys;   // keys: ghosts at the neighboring keyframes instead of every step
    int onion_before, onion_after, onion_step;
    float onion_opacity;
    bool paths_on;
    int paths_before, paths_after; // frames around the current one (0 and 0: the whole range)
    struct MotionPaths* paths;   // cache (app_anim.c)
    // Plan item I10 (anim_trail.h): ghosts of the deformed mesh with the onion skin, and motion paths whose keyed
    // points are dragged (app_trail.c). Both off until the animator turns them on in the overlays popover.
    bool onion_mesh, paths_edit;
    struct TrailDrag* trail_drag; // the path point being dragged, NULL
    // Mesh picking (meshpick.h, app_pick.c): the animator's switch (rigs turn the feature on), the runtime tables and
    // the control bone whose region is under the mouse (-1), recomputed when the mouse moves
    bool mesh_pick_on;
    struct MeshPick* mesh_pick;
    int pick_hover_bone;
    bool pick_hover_valid;
    float pick_hover_x, pick_hover_y;

    // Animation render (Ctrl+F12): frames in the output format, image files or one movie (app_output.c)
    bool anim_render;
    int anim_render_saved, anim_render_skipped;
    int anim_last_frame; // the animation's last rendered frame (the temporal denoise goes on only from the frame before)
    char anim_render_prefix[TL_PATH_MAX]; // the last frame written, or the movie
    struct VideoWriter* anim_video;      // open while a movie renders
    RenderDone render_done;              // what the last animation render wrote (the render window shows and opens it)
    bool render_save_open;               // Image > Save As window (ui_output.c)
    // The sequencer's render (Post Processing > Sequencer, app_output.c): F12 and Ctrl+F12 make the edit's frames
    // (seq_render.h) when it has picture strips; its image is the render result while `active`
    struct {
        bool active, running, anim;
        int frame, first, last, saved, w, h;
        float* px;      // the frame: premultiplied RGBA (sRGB values)
        float* display; // w * h * 3, straight sRGB 0..1 (the image files')
        float* linear;  // w * h * 3, scene-linear (EXR)
        float* alpha;   // w * h
        uint8_t* rgba;  // over black, 8-bit (the movie's frame, the window's texture)
        double t0, elapsed, last_show;
        struct VideoWriter* video;
        char path[TL_PATH_MAX]; // the movie, or the last frame written
    } seq_out;

    // Workspaces, each a tree of areas (screen.h) the user resizes, splits, joins and switches editors in
    int workspace;                      // kind (WS_*) of the active tab
    WorkspaceList ws;                   // the tabs (workspace.h)
    int ws_active;                      // index of the shown tab
    // 3D viewport areas: each keeps its view (with its shading) and its Rendered preview. The active one, under the
    // mouse or the last used, lives in app->view: input, overlays and operators use it.
    Area3D area3d[TL_MAX_VIEW3D];
    int active_view;                    // area3d slot whose view is app->view, -1: no 3D viewport in the workspace
    int maximized_area;                 // area id filling the window (Ctrl+Space), -1
    int border_drag;                    // split node whose border is being dragged, -1
    int preview_samples;                // Rendered viewport sample limit
    bool node_editor_hovered;
    bool shader_world_request; // the World tab's Edit in Shader Editor: the Shader Editors switch to the World (node_editor.c)
    FloatWindow floats[TL_MAX_FLOATS];  // floating windows, drawn over every workspace
    int float_next_id;
    int float_hover_area;               // the floating 3D viewport whose content is under the mouse (last frame), -1
    int hover_editor;                   // EditorType under the mouse (last frame), for F1

    // Preferences (Edit > Preferences), saved in %APPDATA%\Tlender\userpref.ini
    Prefs prefs;
    char prefs_path[TL_PATH_MAX];
    bool show_prefs;
    bool prefs_dirty;          // saved shortly after the last change
    double prefs_dirty_time;
    bool prefs_unsaved;        // changed since userpref.ini was written (Auto-Save Preferences off, or factory settings)
    bool prefs_factory;        // factory settings loaded: not written until Save Preferences (as Blender)
    bool safe_start;           // the last start closed in its first seconds (main.c): this one opens with the factory
                               // tabs, in memory only (the saved interface stays), and checks for an update at once
    bool layout_unsaved;       // the tabs/areas changed since the interface was saved (as Blender's startup file: only
                               // Save Preferences keeps them; a restart and File > New bring the saved ones back)
    bool open_factory_confirm; // File > Defaults > Load Factory Settings asks first
    bool ui_edit_mode;         // Preferences > Customize > Edit the interface: right click hides / moves menu items, shelf
                               // buttons and panels (hidden ones show dimmed)
    int open_ui_preset_confirm; // an interface preset was applied: ask to keep it (the countdown goes back), 0 none
    float dpi_scale;           // monitor content scale; ui_scale = dpi_scale * prefs.resolution_scale
    bool scale_changed;        // apply the new scale/theme before the next frame
    bool keymap_capturing;     // the keymap editor waits for a key: no shortcuts run
    // A keymap action run from a menu (Quick Favorites, F3 search) as if its key were pressed over inject_editor; it
    // expires after a few frames when nothing takes it (another context).
    int inject_action, inject_age, inject_editor;
    bool corner_drag;          // an area corner is being dragged (split, join, swap, duplicate)
    bool hide_toolbar;         // T: the 3D viewport's toolbar
    // Z: Blender's shading pie (ui_overlays.c): open at pie_x/pie_y over the active view since pie_t0
    // (the key released after the mouse moved picks the item under it, as in Blender).
    bool pie_open;
    int pie_kind; // PieKind: which pie is open (Z shading, Ctrl+Tab modes)
    float pie_x, pie_y;
    double pie_t0;
    // The active object's gizmo being dragged (ui_overlays.c): 0 none, 1 light size, 2 spot size, 3 camera lens; the
    // value it started from and the mouse distance it started at.
    int obj_gizmo_drag;
    float obj_gizmo_value0, obj_gizmo_d0;

    // Tools and viewport state
    int tool;                  // UiTool
    int mesh_tool;             // MeshTool (app_meshtool.h): the Edit Mode tool of a mesh, MT_NONE: `tool` applies
    struct MeshToolState* mts; // its runtime (app_meshtool.c), made on first use
    signed char model_tools[32]; // per tab kind (WS_*): the Object Mode "Modelagem" group 1 shown, -1 hidden, 0 its default
    bool open_context_menu;    // right click in the viewport

    // Autosave: edit_serial grows on every undo step
    unsigned edit_serial, autosave_serial;
    double last_autosave;
    char autosave_path[TL_PATH_MAX];
    // Rig primitives (ui_rig_props.c): the driver editor's active driver (-1)
    int driver_active;
    bool driver_editor_request; // the next Graph Editor drawn shows its drivers
    // Rig performance (app_rigperf.c): Check Rig's items of the armature object rig_issue_arm, Skip Deformation While
    // Dragging (the animator's switch, every view), Weight Paint's Limit Total value.
    struct RigIssue* rig_issues;
    int rig_issue_count, rig_issue_arm;
    bool rig_checked;
    bool rig_skip_deform_drag;
    int weights_limit;
    struct MergeUi* merge; // merging tools (app_merge.c), created on first use
    struct CollUi* coll_ui; // the collection menus (app_collections.c), created on first use
    // Hard surface modeling (app_hs.h): Adjust Last Operation, the modal tools, snapping caches; created on first use
    struct HsState* hs;
    struct RetopoState* retopo; // the Retopology workspace (app_retopo.h)
    struct LightingApp* lighting; // the Lighting workspace: tools, the Light Editor, the mixes (app_lighting.h)
    // Modifiers (app_modifiers.c, ui_modifiers.c): the copied modifier (Ctrl+C over its panel), the panel under the
    // mouse (an index into scene.mods, -1) and the drawn cut (BoxCutter) being made
    Modifier mod_clipboard;
    bool mod_clip_valid;
    int mod_hover;
    struct BoxCut* boxcut;
    // Sculpt Mode (app_sculpt.h): the session, the stroke, the gestures and modals; created on first use
    struct SculptApp* sculpt;
    // Texture Paint mode (app_texpaint.h): the tools, the stroke, what the view shows; created on first use
    struct TexPaintApp* texpaint;
    bool open_mode_menu; // Ctrl+Tab on a mesh: the modes at the mouse (Blender's pie)
    // The camera (app_camera.h): the focus eyedropper (CamPick), the focus being dragged in the view (the camera, the
    // distance it started from, where the drag started) and the render window's zoom (0 = fit) and pan.
    int cam_pick;
    int cam_focus_drag;   // camera object + 1 being dragged, 0 none
    float cam_focus0, cam_drag_x0, cam_drag_y0;
    float render_zoom, render_pan_x, render_pan_y;
    // The Animation Timeline (A1, app_animtl.c / ui_anim_timeline.c): the playblast's settings and its window, the
    // pose library's preview jobs (struct of app_animtl.c) and the animator's tool settings.
    PlayblastSettings playblast;
    bool playblast_dialog;
    struct AnimTlApp* animtl;
} App;

// Modifier stack operations (app_modifiers.c), on the modifier `index` of scene.mods (Paste: the active object).
typedef enum ModOp {
    MODOP_APPLY = 0, MODOP_DUPLICATE, MODOP_DELETE, MODOP_COPY, MODOP_PASTE, MODOP_COPY_TO_SELECTED, MODOP_MOVE_UP,
    MODOP_MOVE_DOWN, MODOP_MOVE_FIRST, MODOP_MOVE_LAST,
    MODOP_INSTANCE_TO_SELECTED, MODOP_MAKE_UNIQUE, MODOP_SEL_FROM_EDIT // I26
} ModOp;
int app_mod_add(App* app, int type); // on the active mesh object; the new modifier's index or -1
void app_mod_op(App* app, int index, int op);
void app_mods_apply_all(App* app, bool booleans_only); // the active object's modifiers (not the Armature)
// Bool Tool: the selected meshes cut the active one. brush: non-destructive (Boolean modifiers, the cutters as wire,
// out of the render); else applied and the cutters deleted (Auto Boolean).
typedef enum BoolToolOp { BOOLTOOL_DIFFERENCE = 0, BOOLTOOL_UNION, BOOLTOOL_INTERSECT, BOOLTOOL_SLICE } BoolToolOp;
void app_bool_tool(App* app, int op, bool brush);
// The drawn cut (BoxCutter): begin arms it; update runs it each frame while active (true: it took the mouse)
typedef enum BoxCutShape { BOXCUT_BOX = 0, BOXCUT_CIRCLE, BOXCUT_POLYGON } BoxCutShape;
typedef enum BoxCutMode { BOXCUT_DIFFERENCE = 0, BOXCUT_UNION, BOXCUT_SLICE, BOXCUT_INSET, BOXCUT_MODE_COUNT } BoxCutMode;
void app_boxcut_begin(App* app);
bool app_boxcut_update(App* app, float mx, float my);
void app_boxcut_cancel(App* app);
bool app_boxcut_active(const App* app);
int app_boxcut_shape(const App* app);
int app_boxcut_mode(const App* app);
int app_boxcut_outline(const App* app, float (*xy)[2], int cap); // screen points of the outline being drawn

typedef enum UiTool { TOOL_SELECT = 0, TOOL_MOVE, TOOL_ROTATE, TOOL_SCALE, TOOL_TRANSFORM, TOOL_COUNT } UiTool;

struct Manip;

// Scene operations (they also manage GPU resources of removed meshes).
void app_add_primitive(App* app, PrimitiveType type);
void app_add_camera(App* app);
void app_add_light(App* app, int type); // LightType
void app_delete_selected(App* app);
void app_delete_selected_objects(App* app); // objects only (leaves Edit Mode): the Outliner
void app_duplicate_selected(App* app, bool start_grab);
// app_clipboard.c: Alt+D (the copies share the data, then the move), Ctrl+C / Ctrl+V of objects (a buffer file other
// Tlenders read too), Shift+D in Edit Mode (mesh or armature, then the move).
void app_duplicate_linked(App* app);
void app_copy_objects(App* app);
void app_paste_objects(App* app);
void app_edit_duplicate(App* app);
void app_frame_selected(App* app);
void app_frame_all(App* app);
void app_set_status(App* app, const char* fmt, ...);
void app_script_event(App* app, const char* name); // the scripts' handlers: "load_post", "save_post" (ui_script.c)
void app_select_all(App* app, int action); // 0 select, 1 deselect, 2 invert
// Object Mode's Select menu (Blender's): every visible object of a type joins the selection (Select All by Type), the
// scene camera alone (Select Active Camera; -1 without a camera), and Select Grouped (SELGROUP_*) from the active
// object. Return how many objects are selected after it (app_select.c).
enum { SELGROUP_CHILDREN = 0, SELGROUP_CHILDREN_IMMEDIATE, SELGROUP_PARENT, SELGROUP_TYPE, SELGROUP_COLLECTION,
       SELGROUP_COUNT };
int app_select_by_type(App* app, int type);
int app_select_active_camera(App* app);
int app_select_grouped(App* app, int which);
void app_set_object_selection(App* app, int index, bool extend);

void app_add_armature(App* app);
void app_add_empty(App* app);
void app_add_gpencil(App* app); // Add > Grease Pencil > Blank
void app_gpencil_shutdown(App* app);    // app_gpencil.c: the Draw Mode session freed
void app_gpencil_gesture(App* app);     // two / three fingers: the stroke being drawn goes without an undo step
void app_gpencil_blank_frame(App* app); // Insert Blank Keyframe on the active layer
void app_gpencil_duplicate_frame(App* app); // Insert Keyframe > Duplicate Active
void app_gpencil_delete_frame(App* app);    // Delete Frame (the one shown, active layer)
void app_gpencil_menu(App* app, int menu);  // asks the UI for a Draw Mode menu (GpMenu)
struct GpShape* app_gpencil_shape(App* app);       // the session's shape (made on first use; NULL without memory)
void app_gpencil_shape_confirm(App* app);          // the shape being made goes into the drawing (one undo step)
void app_gpencil_shape_subdiv(App* app, int delta); // subdivisions of the current shape tool
void app_gpencil_shape_sync(App* app);             // the live stroke follows the shape and the pencil's settings
void app_gpencil_shape_extrude(App* app);          // E from the touch bar: a new piece from the end
void app_add_lattice(App* app); // a 2 x 2 x 2 Lattice object at the 3D cursor
// New objects go to the 3D cursor (Scene.cursor); in a mesh's Edit Mode the primitive joins the edited mesh there.
// Shift+right click places the cursor (on the surface under the mouse, else at its depth); Shift+S snaps it.
void app_cursor_place(App* app, float mx, float my);
typedef enum CursorSnap {
    CURSOR_TO_SELECTED = 0, CURSOR_TO_ACTIVE, CURSOR_TO_ORIGIN, SELECTION_TO_CURSOR, SELECTION_TO_CURSOR_OFFSET
} CursorSnap;
void app_cursor_snap(App* app, int op); // CursorSnap

// Modes. app_set_mode enters a mode on the active object (when its type allows it) or returns to Object Mode.
bool app_set_mode(App* app, int mode);
// Pipeline (app_pipeline.c, ui_pipeline.c; pipeline.h): File > Link / Append / Pipeline, the libraries watched each
// second, and the modes a linked object allows (the department's permissions)
struct PipeLinkOptions;
void app_pipeline_link_dialog(App* app, bool append); // the Link (or Append) window
void app_pipeline_window(App* app);                   // shows the Pipeline window
bool app_pipeline_link(App* app, const char* path, const struct PipeLinkOptions* opt);
bool app_pipeline_append(App* app, const char* path);
bool app_pipeline_reload(App* app, int lib);          // -1: every library
void app_pipeline_unlink(App* app, int lib, bool make_local);
bool app_pipeline_relocate(App* app, int lib, const char* path);
bool app_pipeline_revert(App* app, int object, uint32_t cats);
void app_pipeline_set_department(App* app, int role);
void app_pipeline_tick(App* app);                     // main loop: watches the files (auto reload)
bool app_pipeline_mode_allowed(App* app, int object, int mode); // false with the reason in the status bar
void ui_pipeline_draw(App* app);                      // the Link and Pipeline windows (ui_draw)
void ui_pipeline_file_menu(App* app);                 // File > Link... / Append... / Pipeline...
bool app_mode_allowed(const App* app, int mode); // for the active object
Object* app_mode_object(App* app);               // edit_object, NULL in Object Mode
Mesh* app_edit_mesh(App* app);                   // Edit Mode of a mesh
Armature* app_edit_armature(App* app);           // Edit Mode of an armature
Curve* app_edit_curve(App* app);                 // Edit Mode of a curve
Armature* app_pose_armature(App* app);           // Pose Mode
// Multi-object Edit Mode. app_edit_set_list puts objects in the mode's list (the active one first, duplicates and
// objects sharing a data block with one already in it left out) and syncs Object.in_edit.
void app_edit_set_list(App* app, const int* objects, int count);
void app_edit_sync_flags(App* app);
bool app_in_edit(const App* app, int object);   // in the list (any mode with a list: Edit Mode)
bool app_edit_multi(const App* app);            // Edit Mode with more than one object
bool app_edit_object_has_selection(App* app, int object);
// EDIT_EACH runs its body once per object in Edit Mode with edit_object set to it (the active one last, so its
// status and results stay), pushing the undo steps the body asks for once at the end. skip_unselected leaves out the
// objects with nothing selected (the active one still runs when none has a selection: its message shows). Outside a
// multi-object Edit Mode it runs once. EDIT_EACH_RETURN, first in an operator: runs the operator for each object and
// returns (inside the loop it does nothing, so the call below it is the operator's own body).
typedef struct EditEach {
    int k, active, n;
    bool real, done;
    int list[TL_MAX_EDIT_OBJECTS];
} EditEach;
EditEach app_edit_each_begin(App* app, bool skip_unselected);
bool app_edit_each_next(App* app, EditEach* e);
bool app_edit_each_wanted(const App* app);
bool app_edit_each_defer_undo(App* app, const char* label); // undo_push inside EDIT_EACH: kept for the loop's end
void app_edit_each_frame(App* app); // once a frame (main.c): an EDIT_EACH left open (a return or break in its body) ends
// One gesture of the user, one undo step (app_gesture.c): between app_undo_gesture_begin and app_undo_gesture_end every
// undo_push is held (app_undo_gesture_holds is undo_push's first check), so a mode entered or left inside a creation
// pushes no step of its own and Ctrl+Z goes back to the state before the gesture; the outermost _end pushes one step
// with its label (NULL: none). Begin and end are paired inside one function.
void app_undo_gesture_begin(App* app);
void app_undo_gesture_end(App* app, const char* label);
bool app_undo_gesture_holds(const App* app);
#define EDIT_EACH(app, skip_unselected) for (EditEach _ee = app_edit_each_begin((app), (skip_unselected)); app_edit_each_next((app), &_ee);)
#define EDIT_EACH_RETURN(app, skip_unselected, call)                                                                 \
    do {                                                                                                             \
        if (app_edit_each_wanted(app)) {                                                                             \
            EDIT_EACH(app, skip_unselected) call;                                                                    \
            return;                                                                                                  \
        }                                                                                                            \
    } while (0)
// The object in Edit Mode whose element is under the mouse (the nearest; -1 none; one object in the mode: that one): the tools that
// work where the mouse is (Loop Cut, Knife, Poly Build, loop select) switch to it.
int app_edit_object_at(App* app, float mx, float my);
void app_edit_set_active(App* app, int object); // edit_object and the scene's active object
// Isolating (app_isolate.c): Local View of the active 3D view (Numpad /: the selected objects, or the ones in Edit Mode;
// again: back to every object and the view as it was), H / Shift+H / Alt+H in Edit Mode (mesh elements, curve points,
// bones) and Shift+H in Object Mode.
bool app_local_view_toggle(App* app);
void app_edit_hide(App* app, bool unselected);
void app_edit_reveal(App* app);
void app_hide_unselected_objects(App* app);
// The selection over the totals of every mesh in Edit Mode (the status bar and the viewport's statistics), false: none.
typedef struct EditCounts {
    uint32_t sel_verts, verts, sel_edges, edges, sel_faces, faces, tris;
} EditCounts;
bool app_edit_counts(App* app, EditCounts* c);
// Mesh picking (app_pick.c). Active: Pose Mode, the rig has it on (Armature.mesh_pick) and so has the animator.
bool app_mesh_pick_active(App* app);
void app_mesh_pick_toggle(App* app);            // the animator's switch (header button, Alt+M); turns the rig's on too
bool app_mesh_pick_shown_on(App* app);          // the switch and the rig both on: the button shows blue
// Rig performance (app_rigperf.c)
void app_apply_skinning_prefs(App* app);        // Preferences > Viewport > Armature Deformation to the renderer
bool app_animating(const App* app);             // playback, or a transform in Pose Mode: the views' proxies apply
void app_rigperf_tick(App* app);                // each frame before app_evaluate (deformation frozen while dragging)
void app_rig_check(App* app, int arm);          // Check Rig of an armature object into app->rig_issues
void app_rig_issue_select(App* app, int i);     // its bone (Pose Mode), driver (editor), group or vertices
void app_pose_select_bone(App* app, int object, int bone); // the only selected bone, in Pose Mode
void app_rig_issue_fix(App* app, int i);        // one undo step, then checked again
void app_rig_fix_all(App* app);
void app_weights_limit_total(App* app, int limit, bool deform_only); // Weight Paint > Weights
void app_weights_normalize_all(App* app, bool deform_only);
void app_mesh_pick_hover(App* app, float mx, float my, bool inside); // the highlighted region follows the mouse
// A Pose Mode click on a mesh region selects its control (extend: Shift; again: the same spot as the last click,
// which takes the next candidate). False when the mouse is not on a region, or a visible bone there wins.
bool app_mesh_pick_click(App* app, float mx, float my, bool extend, bool again);
// Control bone of the region under the mouse (-1: none, or a visible bone wins there).
int app_mesh_pick_bone_at(App* app, float mx, float my);
// Edit Mode of a mesh: the selected faces go to the named bone ("": back to automatic). Returns how many changed.
uint32_t app_mesh_pick_assign(App* app, const char* bone);
int app_mesh_pick_detect(App* app, Armature* a); // Detect Controls (one undo step); returns how many changed
void app_mesh_pick_free(App* app);
Mesh* app_paint_mesh(App* app);                  // Weight Paint
Mesh* app_vpaint_mesh(App* app);                 // Vertex Paint: the painted mesh, NULL in other modes
bool app_vpaint_fill(App* app);                  // Shift+K: the brush color on every corner (one undo step)
// Weight Paint: the armature deforming the painted mesh (its object index), -1.
int app_paint_armature(App* app);
void app_toggle_edit_mode(App* app);             // Tab
void app_toggle_pose_mode(App* app);             // Ctrl+Tab: Pose (armature) or Weight Paint (mesh)
void app_set_select_mode(App* app, SelectMode mode);
// Select Linked: Ctrl+L from the selection, L (deselect: Shift+L) the part under the mouse; one undo step.
void app_select_linked(App* app, bool pick, bool deselect);
void app_extrude(App* app);                      // E: faces/edges/vertices, or bones in an armature
void app_extrude_axis(App* app, int axis);       // the same constrained: 0..2 orientation axes, 3 the normal
bool app_edit_median(App* app, vec3* median_local);
void app_edit_translate_selected(App* app, vec3 delta_local);

// Parenting (Ctrl+P / Alt+P in Object Mode): the selected objects become children of the active one.
void app_parent_set(App* app, int op);           // ParentOp
void app_parent_clear(App* app, int op);         // ParentClearOp
// Alt+G / Alt+R / Alt+S: location, rotation or scale back to rest (objects, or pose bones in Pose Mode).
void app_clear_transform(App* app, int channels);
// Armature Edit Mode: Shift+A adds a bone at the 3D cursor, Ctrl+P / Alt+P parent the selected bones
// to the active one (connected or keeping the offset) or clear it.
void app_bone_add(App* app);
void app_bone_parent_set(App* app, bool connected);
void app_bone_parent_clear(App* app, bool disconnect_only);
// Weight Paint
void app_vgroup_add(App* app);
void app_vgroup_remove(App* app);
void app_vgroup_remove_all(App* app);              // every group of the active mesh
// Renaming, one undo step each (no step when the name doesn't change). A bone takes its vertex groups and bone
// parents along, as in Blender; an object's taken name becomes "name.NNN".
void app_rename_object(App* app, int index, const char* name);
void app_rename_bone(App* app, Armature* a, int bone, const char* name);
void app_rename_vgroup(App* app, Mesh* m, int group, const char* name);
bool app_rename_target(App* app, RenameTarget* t); // what F2 renames, with its current name
void app_rename_apply(App* app, const RenameTarget* t, const char* name);
void app_vgroup_clear(App* app);                   // every vertex leaves the active group
// Edit Mode: the selected vertices join the active group with app->vgroup_weight (assign) or leave it; leave every
// group; select or deselect the vertices in the active group.
void app_vgroup_assign(App* app, bool assign);
void app_vgroup_remove_from_all(App* app);
void app_vgroup_select(App* app, bool select);
// Ctrl+click: selects the bone under the mouse and makes its group active (Weight Paint), or the bone (Pose Mode).
bool app_select_bone_at(App* app, float mx, float my, bool extend);
void app_paint_stroke_begin(App* app, float mx, float my);
void app_paint_stroke_update(App* app, float mx, float my);
void app_paint_stroke_end(App* app);
bool app_paint_sample(App* app, float mx, float my); // Ctrl+right click: brush weight from the surface
void app_brush_modal_begin(App* app, int what);      // F radius, Shift+F strength
// Hair (app_hair.c). Add > Hair on the active mesh (HairPreset), each one undo step; Sculpt Mode strokes (one undo step
// each); the brush in use; operations of the Hair properties.
void app_add_hair(App* app, int preset);
HairBrush* app_hair_brush(App* app);
void app_hair_stroke_begin(App* app, float mx, float my);
void app_hair_stroke_update(App* app, float mx, float my);
void app_hair_stroke_end(App* app);
Hair* app_hair_active(App* app);       // the active object's hair, NULL
void app_hair_changed(App* app, const char* label); // after a settings change: one undo step
void app_hair_reattach(App* app);
void app_hair_grow(App* app, int count, float length, int points);
// The dynamics' bake of a hair object (scene_hair_bake with a progress bar, cancellable) and freeing it
void app_hair_bake(App* app, int obj);
void app_hair_free_bake(App* app, int obj);
void app_hair_clear_guides(App* app);
// Ctrl+Alt+S: scales the B-Bone display size of the selected bones (app_bbone.c); update returns false once it ended.
// Curves (app_curve.c). Add > Curve (in a curve's Edit Mode: its splines join the edited curve); Edit Mode: selection,
// the operators (each one undo step), Ctrl+right click, the Ctrl+T / Alt+S modals; Object > Convert.
void app_add_curve(App* app, int prim);
bool app_curve_click(App* app, float mx, float my, bool extend);
bool app_curve_box(App* app, float x0, float y0, float x1, float y1, int op);
bool app_curve_tool_pick(App* app, float x, float y);
void app_curve_select_all(App* app, int action);
bool app_curve_selection_bounds(App* app, vec3* bmin, vec3* bmax);
void app_curve_select_linked(App* app, bool pick, float mx, float my, bool deselect);
void app_curve_extrude(App* app);
void app_curve_duplicate(App* app);
void app_curve_add_vertex(App* app, float mx, float my);
void app_curve_set_handle(App* app, int type);
void app_curve_toggle_cyclic(App* app);
void app_curve_make_segment(App* app);
void app_curve_subdivide(App* app, int cuts);
void app_curve_delete(App* app, int mode);
void app_curve_switch_direction(App* app);
void app_curve_set_type(App* app, int type);
void app_curve_smooth(App* app);
void app_curve_modal_begin(App* app, int kind, float mx, float my); // 1 tilt, 2 radius
void app_curve_modal_update(App* app, float mx, float my, bool snap, int end); // end: 0 running, 1 confirm, -1 cancel
void app_convert(App* app, bool to_mesh);
void app_bbone_size_begin(App* app);
bool app_bbone_size_update(App* app, float mx, float my, int end); // end: 0 running, 1 confirm, -1 cancel
// Automatic weights of object index `object` (a mesh) from armature a: done right away when quick, otherwise in the
// background (see WeightTask). Returns false when it could not start.
bool app_weights_auto(App* app, int object, const Armature* a, mat4 rel);
void app_weight_tasks_tick(App* app);   // every frame: applies the finished ones (one undo step each)
void app_weight_tasks_cancel(App* app); // all of them (undo, new or opened file, quit)
void app_weight_task_cancel(App* app, int slot);
int app_weight_tasks_running(const App* app);

// --- Background and blocking work (app_busy.c, tasks.h) ---
// Runs fn(app, user) at the start of the next frame's loop, outside the ImGui frame: what a button asks for that must
// run with a progress bar (a render's scene build, an import). False when the queue is full.
bool app_defer(App* app, void (*fn)(App* app, void* user), void* user);
void app_run_deferred(App* app); // main loop, between frames
void app_smoke_tick(App* app);   // TLENDER_SMOKE=1: the smoke test drives the app one action every few frames (app_smoke.c)
// Between the platform backend's new frame and igNewFrame: the mouse place a smoke phase holds (app_smoke_hold_mouse),
// given again after the backend's own (with the window focused and the system cursor outside it, the backend gives
// the system cursor's place every frame, after the events queued by the phase).
void app_smoke_input(App* app);
bool app_smoke_holds_quit(void); // the smoke fuzz runs: a quit it asked for is ignored
bool app_in_frame(void);         // inside igNewFrame .. igRender (a pump can't draw then)
// Runs fn as a blocking task: a task in the registry and, outside a frame, a pump that redraws the window (the UI as
// it was, input blocked, the progress in front) whenever fn reports with task_step. Esc asks to cancel (cancellable).
void app_busy_run(App* app, const char* name_msgid, const char* detail, int flags, void (*fn)(App* app, void* user),
                  void* user);
// Every frame: the registry's tasks of the GPU kernel compiles, the Render X prepass and the denoiser.
void app_tasks_tick(App* app);
// The Real-Time engine's prewarm (app_rt_prewarm.c): started when a heavy .tlend is opened, taken by the first F12
struct RtPrewarm;
void app_rt_prewarm_start(App* app, const char* path);
void app_rt_prewarm_tick(App* app);              // every frame: drops it when the scene changed or it grew old
struct RtPrewarm* app_rt_prewarm_take(App* app); // NULL when there is none for the scene as it is now
void app_rt_prewarm_drop(App* app);
bool app_rt_prewarm_pending(const App* app);      // one is being made or waiting for an F12
void app_kernels_prefetch_tick(App* app); // the open scene's kernels asked for when it changed (gpu_device_prefetch_scene)
// Draws one frame with ImGui's draw data (main.c): the main loop and the pump.
void app_frame_present(App* app);
// Evaluates parents, poses and deformations (every frame, and before rendering).
void app_evaluate(App* app);

// Modal transform on the selection (objects or vertices)
void app_transform_begin(App* app, ModalMode mode, const char* undo_label);
void app_transform_update(App* app, float mx, float my, bool snap);
void app_transform_end(App* app, bool confirm);
// G / R / S pressed during the transform: switch mode (R during a rotation: trackball).
void app_transform_switch(App* app, ModalMode mode);
bool app_transform_pivot(App* app, vec3* pivot); // the pivot point of the selection (Individual Origins: the median)
XformCtx app_xform_ctx(App* app);
// Manipulator of the active tool around the selection (false when hidden), and a drag on one of its handles.
bool app_manip(App* app, struct Manip* g);
void app_manip_begin(App* app, const struct Manip* g, int part, float mx, float my);
void app_orientation_axes(App* app, vec3 axes[3]);

// Undo / redo
void undo_reset(App* app);
void app_undo_states_free(UndoState** states, int count); // the states of a parked scene's history (app_scenes.c)
// The undo history's memory: every state's bytes and the shared mesh blocks; and its limit (0: none) from Preferences
size_t app_undo_memory(const App* app);
size_t app_undo_memory_limit(const App* app);
// The scenes of the file (app_scenes.c, scene_set.h): switching (Blender's Scene selector), New / Copy Settings / Linked
// Copy / Full Copy (SceneNewKind; made and shown), delete, rename; the embedded scenes every UI frame; the layers
// (Background, Overlay) of a final render: prepared before its job, put over each read of its image.
void app_scenes_init(App* app);
bool app_scene_switch(App* app, int slot);
int app_scene_new(App* app, int kind);
bool app_scene_delete(App* app, int slot);
void app_scene_rename(App* app, int slot, const char* name);
void app_scenes_tick(App* app);
void app_scenes_file_changed(App* app);
bool app_scenes_render_wants_alpha(App* app);
void app_scenes_render_prepare(App* app);
void app_scenes_render_composite(App* app);
void app_scenes_render_read_alpha(App* app);
void app_view_layer_activate(App* app, int index); // the view layer selector (render_layers.h: view_layer_set_active)
double app_gpu_memory_used_mb(App* app);       // the GPU memory in use (VK_EXT_memory_budget; 0: unknown)
double app_scene_mesh_gpu_mb(const Scene* s);  // what the scene's meshes hold on the GPU (their vertex and index buffers)
// File > Import > Blender as new scenes (app_io.c): every Scene of the .blend parked in this file (the one shown stays)
struct BlendImportOptions;
bool app_import_blend_scenes(App* app, const char* path, const struct BlendImportOptions* opt, char* report, size_t report_cap);
void undo_push(App* app, const char* label);
void undo_amend(App* app); // the newest step captured again (Adjust Last Operation changed it)
void app_undo(App* app);
void app_redo(App* app);
const char* undo_label(const App* app, int offset); // offset 0 = current, 1 = next redo
// The undo history (Edit > Undo History): the label of state i (0 the oldest, "Original"; undo_count of them) and
// jumping straight to one of them, back or forward, as that many undos or redos.
const char* undo_step_label(const App* app, int i);
bool app_undo_goto(App* app, int i);

// Files (actions that discard changes go through app_request)
void app_request(App* app, PendingAction action);
// Opens a file after the "save changes?" prompt (the recent files of the splash and File > Open Recent).
void app_open_path_request(App* app, const char* path);
void app_run_pending(App* app);
bool app_save(App* app, bool save_as);
bool app_save_incremental(App* app); // File > Save Incremental: the file's next name (view_history.h path_increment), never over a file
bool app_open_path(App* app, const char* path);
void app_update_title(App* app);
// File > Import / Export (app_io.c). The import goes into the current scene as one undo step; report gets a short
// translated summary (counts, then what was ignored).
struct BlendImportOptions;
struct BlendExportOptions;
struct BlendExportReport;
bool app_import_blend(App* app, const char* path, const struct BlendImportOptions* opt, char* report, size_t report_cap);
bool app_export_blend(App* app, const char* path, const struct BlendExportOptions* opt, struct BlendExportReport* rep);
// File > Import / Export of an interchange format (io_formats.h): one undo step for an import, the status line and a
// translated summary of the report (report may be NULL).
struct IoImportOptions;
struct IoExportOptions;
struct IoReport;
bool app_import_format(App* app, int format, const char* path, const struct IoImportOptions* opt,
                       struct IoReport* rep, char* report, size_t report_cap);
bool app_export_format(App* app, int format, const char* path, const struct IoExportOptions* opt,
                       struct IoReport* rep, char* report, size_t report_cap);

// Rendering
void app_render_init(App* app);   // after the Vulkan context: GPU ray tracing device
void app_render_start(App* app);
void app_render_stop(App* app);
void app_render_tick(App* app);   // every frame: keeps the GPU job fed
bool app_render_running(const App* app);
// What the first Rendered viewport with the Real-Time engine measured (false: none running).
bool app_realtime_stats(App* app, struct RtStats* st);
// The last Rendered viewport's volumetrics in the Real-Time engine (rt_vol.h): volume objects, froxels, fog, DOF, blur.
void app_realtime_vol_stats(App* app, int* volumes, int* froxels, bool* fog, bool* dof, bool* mb);
// A final render exists (CPU, GPU path tracer or Real-Time), running or finished.
static inline bool app_has_render(const App* app) { return app->render_job || app->gpu_job || app->rt_job; }
void app_render_refresh(App* app); // refreshes the displayed image (call before drawing it)
void app_render_shutdown(App* app);
// Saving renders (app_output.c)
bool app_render_save(App* app);      // Image > Save As (Shift+Alt+S): opens the format dialog (ui_output.c)
bool app_render_save_to(App* app, const char* path, const OutputSettings* o);
bool app_render_write_image(App* app, const char* path, const OutputSettings* o, char* err, size_t cap);
void app_render_animation(App* app); // Ctrl+F12: frames in the scene's output format (image files or a movie)
void app_anim_render_start_failed(App* app); // the job of an animation frame did not start: the animation ends (app_output.c)
void app_anim_render_frame_done(App* app, const float* shown); // a frame of the animation render finished
// The sequencer's render (app_output.c): F12 / Ctrl+F12 when seq_render_active; a frame of the animation per tick
bool app_seq_render_begin(App* app, bool animation); // false: not the sequencer's (the 3D render goes on)
void app_seq_render_tick(App* app);
void app_seq_render_stop(App* app);
void app_seq_render_free(App* app);
void app_render_clear(App* app); // the 3D render's jobs freed (its image is gone)
// The render's image with Grease Pencil over it (gpencil_render.h): shown (the engine's image, denoised or not, w x h x 3)
// unchanged when there is none; its alpha is then what app_render_shown_alpha gives.
const float* app_render_beauty(App* app, const float* shown, int w, int h, bool wait);
// Compositor (app_compositor.c): the scene's compositing tree evaluated on a thread when it or the render changes
#define COMP_VIEWER_IMAGE_KEY "compositor:viewer" // the Viewer as an image (Image Editor), served by app_compositor.c
void app_comp_tick(App* app);          // every frame
void app_comp_new_tree(App* app);      // the default tree (Render Layers -> Group Output, Viewer), an undo step
void app_comp_shutdown(App* app);
bool app_comp_render_active(const App* app); // the scene has a compositing tree and Compositing is on
// The composite of the current render (RGB, top row first) once ready, else NULL: *waiting while it is computed.
// The first call of a render copies its passes and starts the evaluation (which writes the File Output nodes).
// The composite of the current render is ready: its alpha (top row first; NULL: every pixel opaque). False: no composite yet.
bool app_comp_render_alpha(const App* app, const float** alpha);
// The Cryptomatte pass of a kind (cryptomatte.h) for the render the compositor has, computed on first use; NULL: no
// render yet, or a composition is running (ask again).
const struct CryptoPass* app_comp_crypto(App* app, int kind);
// The Volume pass of the current render (S36: w * h * 3, top row first), NULL when the render has none.
const float* app_lighting_render_volume(App* app);
// The Cryptomatte node's row and its eyedropper on the Compositor's backdrop (ui_cryptomatte.c)
bool node_crypto_widget(App* app, Node* node, int node_index, float width);
bool ui_crypto_pick_armed(const App* app);
void ui_crypto_pick_cancel(void);
void node_crypto_pick_arm(int node_index); // the eyedropper button of that node
bool ui_crypto_pick_at(App* app, float u, float v, bool remove);
const float* app_comp_render_result(App* app, const float* shown, const float* noisy, const float* albedo,
                                    const float* normal, int w, int h, bool* waiting);
bool app_comp_take_render_update(App* app); // a newer composite of the current render (the tree changed)
bool app_comp_viewer(App* app, void** texture, int* w, int* h); // the Viewer as an ImGui texture
double app_comp_last_ms(const App* app);
bool app_comp_busy(const App* app);
void app_output_base_dir(const App* app, char* out, size_t cap); // what Blender's "//" stands for

// Animation (app_anim.c). Keys go to the active animation layer.
typedef enum PlayMode { PLAY_LOOP = 0, PLAY_PINGPONG, PLAY_ONCE, PLAY_MODE_COUNT } PlayMode;
typedef enum PoseSlider { POSE_SLIDER_NONE = 0, POSE_SLIDER_BREAKDOWN, POSE_SLIDER_PUSH, POSE_SLIDER_RELAX } PoseSlider;
void app_set_frame(App* app, int frame);
// RG7 (ui_retarget_window.c): after an import added objects from first_new on, a clip of motion opens the Retarget
// window with it as the source. Not while another in-app test runs (TLENDER_SMOKE other than the window's own).
bool ui_retarget_window_offer(App* app, int first_new);
void app_toggle_play(App* app);
void app_anim_tick(App* app);        // every frame: advances playback in real time (and the live AnimGraph)
void app_insert_keyframe(App* app);  // I: keys location/rotation/scale of the selected objects (bones in Pose Mode)
void app_insert_keyframe_channels(App* app, int channels); // K menu: KEY_* groups
void app_delete_keyframe(App* app);  // Alt+I: removes their keys at the current frame
void app_jump_key(App* app, int dir);
void app_autokey(App* app, int object_index); // records a key when auto-keying is on
void app_autokey_bones(App* app);    // the selected pose bones, when auto-keying is on
void app_delete_selected_keys(App* app);
void app_set_selected_keys_interp(App* app, int interp);
AnimFilter app_anim_filter(const App* app); // the timeline's (selected objects or the posed armature, active layer)
void app_anim_changed(App* app);     // keys edited: re-evaluate the current frame
// Layers
void app_layer_add(App* app, int mode);
void app_layer_remove(App* app, int layer);
void app_layer_merge_down(App* app, int layer);
void app_layer_extract(App* app);    // the selection's curves of the active layer to a new layer
void app_layer_members(App* app, int layer, bool add); // selected objects join / leave the layer
void app_layer_select_members(App* app, int layer);
// Pose tools (Pose Mode)
void app_pose_copy(App* app);
void app_pose_paste(App* app, bool flipped);
int app_pose_library_add(App* app, const char* name); // the selected bones' pose as a pose action, -1
void app_pose_library_apply(App* app, int action, float blend, bool flipped);
// The Pose Library editor (ui_poselib.c): who stores the pose (PoseRole) and whether only the selected bones take it
int app_pose_library_add_ex(App* app, const char* name, int role);
void app_pose_library_apply_ex(App* app, int action, float blend, bool flipped, bool only_selected);
void app_pose_slider_begin(App* app, int mode); // PoseSlider
void app_pose_slider_update(App* app, float mx);
void app_pose_slider_set(App* app, float factor); // an exact factor (a number typed during the slider: 0.5 = 50 %)
void app_pose_slider_end(App* app, bool confirm);
void app_select_mirror(App* app, bool extend);  // Shift+Ctrl+M: the mirrored bones
void app_apply_visual(App* app);                // constraints applied to the channels
void app_ikfk_switch(App* app, bool to_fk);     // the active bone's IK chain: snap and switch
void app_bones_hide(App* app, bool hide, bool unselected); // H / Shift+H; unhide = Alt+H
void app_bake(App* app, int start, int end, int step, bool selected_bones, bool clear_constraints);
// X-axis symmetry (app_mirror.c): the X mirror of the mode (Edit: Armature.use_mirror_x, Pose: pose_mirror_x and
// Relative), applied inside G / R / S, Alt+G/R/S, I and auto-keying; Symmetrize, names, Extrude Forked, Mirror Animation.
bool app_mirror_active(App* app);
void app_mirror_toggle(App* app);
void app_mirror_transform_begin(App* app);  // in app_transform_begin, after the bones are saved
void app_mirror_transform_apply(App* app);  // after each step of G / R / S on bones
// Keyed by I and auto-keying: a selected bone, or the mirror of one while Pose Mode's X mirror is on.
bool app_pose_bone_keyed(App* app, const Armature* a, int b);
void app_pose_clear_mirrored(App* app, Armature* a, int channels); // Alt+G/R/S: the mirrors of the selected bones too
void app_extrude_forked(App* app);   // Shift+E: Blender's Extrude Forked
void app_symmetrize(App* app);       // Armature > Symmetrize
void app_bones_autoname(App* app);   // Auto-Name Left/Right
void app_bones_flip_names(App* app); // Flip Names
int app_mirror_anim_object(App* app); // the object Mirror Animation works on (the posed or active one), -1
// Mirrors an action (-1: the object's on the active layer) into a new one ("Walk.espelhado", given to the layer when it
// was the layer's) or in place. One undo step.
void app_mirror_animation(App* app, int action, const MirrorActionOptions* opt, bool new_action);
// Auto-rig (app_autorig.c, autorig.h behind it): the built-in meta-rigs (Add > Armature), Generate / regenerate of
// the active meta-rig (or of the active generated rig's meta-rig), Recalculate Roll of a module, and the animator's
// tools on a generated rig: IK/FK snapping (mode 0 snap, 1 snap + key at the frame, 2 snap + key on start..end) and a
// property changed with the control kept in place (keep: space switch, isolate; keys with auto-keying).
void app_add_metarig(App* app, int preset);
void app_add_mech_rig(App* app, int preset); // Add > Armature > Mecânico (mech_rig.h)
int app_autorig_meta_object(App* app); // -1 when there is none
void app_autorig_generate(App* app);
void app_autorig_fix_roll(App* app, Armature* meta, int bone);
void app_autorig_snap(App* app, int module, bool to_fk, int mode, int start, int end);
void app_autorig_set_prop(App* app, const char* bone, const char* prop, float value, bool keep);
// Timeline markers (Blender's M): at the current frame / the selected ones removed
void app_marker_add(App* app);
void app_marker_remove_selected(App* app);
// Bind Camera to Markers (Blender's Ctrl+B in the timeline, shots.h): the marker at the current frame (made when there
// is none) films through the active camera, else the first selected camera, else the scene's camera; one undo step.
// Returns the marker, -1 without a camera (a status message says so). Unbind: the selected markers lose their camera.
int app_marker_camera_pick(const App* app);
int app_marker_camera_bind(App* app);
int app_marker_camera_unbind(App* app);
// AnimGraph
int app_graph_new(App* app);              // a new graph assigned to the active armature
void app_graph_live(App* app, bool live); // live preview of the active object's graph
// Overlays (drawn by ui.c): motion paths of the selected objects / bones, world positions per frame
typedef struct MotionPath {
    int object, bone;       // bone -1: the object
    int first;              // frame of pts[0]
    int count;
    vec3* pts;
    uint8_t* keyed;         // a key on that frame
} MotionPath;
const MotionPath* app_motion_paths(App* app, int* count);
void app_motion_paths_invalidate(App* app); // the keys changed without an undo step (a drag): recompute on the next draw
// The editable motion path (app_trail.c, with App.paths_edit): the keyed point of a path under the mouse, and its
// drag. Begin on a press (false: no keyed point there), update while the button is down, end on release (confirm: one
// undo step) or on right click / Esc (the keys go back).
bool app_trail_pick(App* app, float mx, float my, int* object, int* bone, int* frame);
bool app_trail_drag_begin(App* app, float mx, float my);
void app_trail_drag_update(App* app, float mx, float my);
void app_trail_drag_end(App* app, bool confirm);
bool app_trail_dragging(const App* app);
bool app_trail_drag_target(const App* app, int* object, int* bone, int* frame);

// UV (app_uv.c). Each operator works on the edited mesh's selected faces and is one undo step; the status line
// reports islands, stretch and time.
typedef enum UvOp {
    UVOP_UNWRAP = 0, UVOP_AUTO, UVOP_SMART, UVOP_CUBE, UVOP_CYLINDER, UVOP_SPHERE, UVOP_VIEW, UVOP_RESET,
    UVOP_SEAMS_FROM_ISLANDS, UVOP_COUNT
} UvOp;
const char* app_uv_op_label(int op); // msgid
void app_uv_op(App* app, int op);
void app_mark_seams(App* app, bool seam);       // Ctrl+E > Mark / Clear Seam on the selected edges
void app_uv_defaults(App* app);                 // operator settings at startup

void app_view_camera(App* app);      // look through the scene camera (each frame while in it)
void app_view_camera_key(App* app);  // Numpad 0: a selected camera becomes the scene camera, then look through it
void app_set_active_as_camera(App* app); // Ctrl+Numpad 0: the active camera becomes the scene camera
// The same into any view (the playblast's copy); false without a scene camera.
bool app_view_camera_into(App* app, View3D* v);
bool app_view_camera_object_into(App* app, View3D* v, int camera); // through that camera object (-1: the one filming)
void app_camera_to_view(App* app);   // Ctrl+Alt+Numpad 0: move the camera to the current view
void app_camera_place_at_view(App* app, int camera); // the same, without undo or keyframe (walk in the camera)

// Materials of the active object (Properties > Material and the Shader Editor)
void app_material_new(App* app);              // new material in the active slot (a copy if one is there)
void app_material_preset(App* app, int preset); // a new material from a preset (material_presets.h) in the active slot
void app_material_assign(App* app, int material);
void app_slot_add(App* app);
void app_slot_remove(App* app);
void app_set_shade_smooth(App* app, bool smooth); // selected objects (Edit Mode: the selected faces)
void app_shade_auto_smooth(App* app, float angle);    // Shade Auto Smooth on the selected objects
void app_shade_smooth_by_angle(App* app, float angle); // Shade Smooth by Angle (Edit Mode: the edited mesh)
void app_mark_sharp(App* app, bool sharp);            // Ctrl+E > Mark / Clear Sharp on the selected edges
// Modeling (app_modeling.c). Weighted Normal: on the selected meshes with Blender's defaults (off when all have it);
// app_wnormal_active: the active mesh has it. Face strength (Edit Mode): the selected faces. Loop selection: Alt+click
// (op: LoopSelectOp; ring: Ctrl+Alt) on the edge under the mouse, and Select Loops (0 Edge Loops, 1 Edge Rings, 2
// Inner-Region, 3 Boundary Loop). The UV map of a mesh: add / remove (one undo step each).
void app_wnormal_toggle(App* app);
bool app_wnormal_active(App* app);
void app_face_strength(App* app, MeshFaceStrength strength);
bool app_loop_select_click(App* app, float mx, float my, bool ring, int op);
void app_select_loops(App* app, int which);
void app_uv_map_add(App* app, Mesh* m);
void app_uv_map_remove(App* app, Mesh* m);
// Blender's Assign / Select / Deselect under the material slots (Edit Mode): the selected faces get the active slot, or
// the faces of the active slot are selected / deselected. Each mesh in Edit Mode, with its object's active slot.
typedef enum { MATSLOT_ASSIGN = 0, MATSLOT_SELECT, MATSLOT_DESELECT } MatSlotOp;
void app_material_slot_faces(App* app, MatSlotOp op);
// Workspace tabs (workspace.h): app->ws.tabs[app->ws_active] is shown; app->workspace is its kind (WS_*), which code
// checks for the behavior of a built-in workspace. app_set_workspace switches to the first tab of a kind (made from
// the built-in one when no tab has it); app_set_workspace_tab to a tab.
void app_set_workspace(App* app, int kind);
void app_set_workspace_tab(App* app, int tab);
// The 2D Animation tab (WS_ANIM2D): entering it puts the active Grease Pencil in Draw Mode; without one in the scene its
// view offers "Criar projeto 2D", which runs this: gpx_scene_add_2d on the scene as it is (nothing removed, no "save
// changes?"), Auto Keying on, the view through the new camera on white paper, Draw Mode, one undo step. False without memory.
bool app_gpencil_project_2d(App* app);
Screen* app_screen(App* app); // the areas of the active tab
void ui_layout_changed(App* app); // (ui_screen.c) the tabs or their areas changed (kept when the preferences are saved)
// (ui_mocap_engine.c, PC) the Mocap tab follows the file: New/Open start it empty with that file's video list ("": none),
// a save keeps the list with the file
void ui_mocap_engine_file_changed(App* app, const char* path);
void ui_mocap_engine_file_saved(App* app, const char* path);
// (ui_extdata.c) File > External Data follows the file: New drops the packed files; an opened file with files this
// computer does not have opens the External Data window and searches them
void ui_extdata_file_new(App* app);
void ui_extdata_after_open(App* app);
void ui_tabs_to_prefs(App* app);
void ui_tabs_from_prefs(App* app);
// Shape keys (app_shapekeys.c), of the active mesh object (Edit Mode: the edited one); one undo step each.
// app_shapekey_set_active in Edit Mode leaves and enters again (the edits go to the old key). value_edited: autokey on
// release; key_value: Insert Keyframe on the value (key_blocks["name"].value). Blend from Shape and Propagate to Shapes
// work in Edit Mode on the selected vertices.
typedef enum ShapeKeyOp {
    SKOP_DUPLICATE, SKOP_TRANSFER, SKOP_FLIP, SKOP_LOCK_ALL, SKOP_UNLOCK_ALL, SKOP_MAKE_BASIS, SKOP_APPLY_BASIS,
    SKOP_APPLY_ALL, SKOP_DELETE_ALL, SKOP_CLEAR, SKOP_RETIME, SKOP_MOVE_TOP, SKOP_MOVE_BOTTOM
} ShapeKeyOp;
Mesh* app_shapekey_mesh(App* app, int* object);
bool app_shapekey_editing(App* app);
void app_shapekey_add(App* app, bool from_mix);
void app_shapekey_remove(App* app);
void app_shapekey_move(App* app, int dir);
void app_shapekey_set_active(App* app, int k);
void app_shapekey_rename(App* app, int k, const char* name);
void app_shapekey_value_edited(App* app, int k, bool released);
void app_shapekey_key_value(App* app, int k, bool undo);
void app_shapekey_op(App* app, ShapeKeyOp op);
void app_shapekey_blend(App* app, int k, float blend, bool add);
void app_shapekey_propagate(App* app);

// Rendered viewport shading: restarts on every scene or view change, refines progressively.
void app_viewport_render_tick(App* app); // every frame, before drawing the UI
void app_viewport_render_stop(App* app); // every 3D viewport
void app_viewport_render_free(App* app, ViewportRender* r); // job, buffers and texture of one
// The view of an area3d slot: app->view for the active one.
View3D* app_area_view(App* app, int slot);
// What the renderer needs this frame from the app: the mode, the edited object, the tools' previews, the outline width.
EditOverlay app_edit_overlay(App* app);
// The Rendered image of the 3D view in area slot `slot` (none while it has no image yet).
ViewImage app_view_image(App* app, int slot);
// Rectangle of an area shown now (a docked one of the workspace, or a floating window's content); false when hidden.
bool app_area_rect(const App* app, int area_id, float* x, float* y, float* w, float* h);
bool app_area_is_float(const App* app, int area_id);
// The mouse may act on the active 3D viewport: no ImGui window over it, or it is the floating one under the mouse.
bool app_view_mouse_free(const App* app);
// A floating window with an editor (EditorType); a 3D viewport starts as a copy of from (NULL: the active view).
// The window covers rect when given (x, y, w, h), else the middle of the screen. Returns its area id, -1 when full.
int app_float_open(App* app, int editor, const View3D* from, const float* rect);
// Shows the manual at a page (topic or chapter id; NULL: where it was): in a Manual area of this workspace, else in a
// floating window (ui_docs.c).
void app_manual_open(App* app, const char* page);

// node_editor.c
void node_editor_draw(App* app, float x, float y, float w, float h);
void node_editor_draw_compositor(App* app, float x, float y, float w, float h); // the scene's compositing tree
void node_editor_draw_simnodes(App* app, float x, float y, float w, float h);    // the scene's simulation nodes (simnodes.h)
void node_editor_draw_crowd(App* app, float x, float y, float w, float h);       // the scene's crowd nodes (crowd.h)
void node_editor_draw_geonodes(App* app, float x, float y, float w, float h);
void node_editor_draw_texgraph(App* app, float x, float y, float w, float h);    // the scene's active texture graph (texgraph.h, I33)    // the active modifier's geometry nodes (geonodes.h)
void ui_draw_spreadsheet(App* app, float x, float y, float w, float h);          // ui_spreadsheet.c: the Spreadsheet (M2f)
// The editor point (node coordinates) under a screen point in the Shader Editor drawn last, false without a material.
bool node_editor_point(App* app, float px, float py, float* x, float* y);
// The tree of the Shader Editor under the mouse (the last one drawn there): a material's (its index in *material) or the
// World's (*material = RENAME_WORLD_TREE); NULL without one.
NodeTree* node_editor_hovered_tree(App* app, int* material);
bool node_editor_node_header(int node, float* x, float* y); // the screen middle of a node's header, last frame
// Value widget of a node input (also used by Properties > Material); records undo.
bool node_socket_value_widget(App* app, NodeTree* t, int node, int sock, float width);
bool node_prop_widget(App* app, Node* node, int prop, float width);
bool node_image_widget(App* app, Node* node, float width); // Image Texture: file and Reload
bool node_attr_name_widget(App* app, Node* node, float width); // Attribute / Color Attribute: the name
bool node_file_output_widget(App* app, Node* node, float width); // the compositor's File Output: the path
bool node_mask_widget(App* app, Node* node, float width); // the compositor's Mask node: the mask (ui_roto.c)
// The settings of node n (image / ramp / props, then the unlinked inputs by panel): Properties > Material and the Shader
// Editor's side panel (ui.c).
void ui_node_settings(App* app, NodeTree* t, int n);
// Color Ramp (Blender's template_color_ramp) in 4 rows of height row from (x, y): + / - / menu and interpolation, the
// band (click picks a stop, drag moves it, Ctrl+click adds one), index and position, color. One undo step per drag.
void node_color_ramp_widget(App* app, Node* node, float x, float y, float w, float row);

bool app_selection_center(App* app, vec3* center); // selected objects (or vertices in Edit Mode)

// Preferences and autosave
void app_prefs_init(App* app);       // loads userpref.ini (before the UI is created)
void app_prefs_changed(App* app);    // marks preferences for saving
// Object Mode operators on the selection (app_object_ops.c over object_ops.h), each one an undo step and a status line
void app_object_apply(App* app, int parts);          // OBJ_APPLY_*: Object > Apply (Ctrl+A)
void app_object_delete_history(App* app, bool keep_deformers, bool all); // Maya's Delete History: the selected meshes, or all
void app_object_group(App* app);                     // Maya's Group: an empty parent of the selection
void app_object_ungroup(App* app);                   // Maya's Ungroup
void app_profile_behavior(App* app);                 // the interface profile's behaviors, after the preferences change
void app_view_history_track(App* app);               // every frame: the view settled somewhere new
void app_view_undo(App* app, bool redo);             // [ and ]: the view of before / after
void app_object_affect_origins(App* app, bool on);   // Options > Affect Only Origins (Maya's edit pivot: Insert, D held)
void app_origin_edit_begin(App* app);                // from app_transform_begin: remembers where the objects were
void app_origin_edit_end(App* app, bool confirm);    // from app_transform_end: the meshes go back to where they were
// Rotate and scale pivots apart from the origin (MI31, object_pivot.h)
void app_object_affect_pivots(App* app, bool on);    // Affect Only Pivots: G / R / S move the pivots, the objects stay
void app_pivot_edit_begin(App* app);                 // from app_transform_begin
void app_pivot_edit_end(App* app, bool confirm);     // from app_transform_end: the objects back, the pivots moved
void app_object_center_pivot(App* app);              // Maya's Center Pivot: the pivots at the center of the geometry
void app_object_bake_pivot(App* app);                // Maya's Bake Pivot: the pivot translations into the location
void app_object_reset_pivot(App* app);               // the pivots back on the origin, the objects staying
// Construction history (MI29, history.h; app_history.c): recorded only while app->construction_history is on
void app_history_primitive_added(App* app, int type);   // app_add_primitive: the generator node of the new mesh
void app_history_op_input(App* app, Mesh* m, const uint8_t* region); // app_hs.c: an operator is about to run on m
void app_history_op_done(App* app, const void* call);   // app_hs.c: it ran (a HsCall)
void app_history_op_redone(App* app, const void* call); // app_hs.c: Adjust Last Operation changed it
void app_history_toggle(App* app, bool on);              // Construction History on / off
struct MeshHistory* app_history_active(App* app);        // the active object's mesh history, NULL
bool app_history_redo(App* app, const char* undo_label, bool push); // after a node's setting changed: the mesh again
bool app_history_delete_node(App* app, int node);
void app_object_origin(App* app, int mode, int center); // ObjOriginMode, ObjOriginCenter: Object > Set Origin
void app_object_select_random(App* app);             // Select > Select Random (half of the objects, another set each time)
void app_object_select_mirror(App* app, bool extend); // Select > Select Mirror (the objects named as the other side)
// Blender's Save Preferences, Revert to Saved Preferences, Save Startup (the user's defaults: startup.ini), Load User
// Defaults and Load Factory Settings (in memory until saved). The interface (tabs and their areas, theme, scale...) is
// part of the preferences; the .tlend is never touched.
bool app_prefs_save_now(App* app);  // the preferences and the interface as it is now (Save Preferences)
bool app_prefs_write(App* app);     // the preferences only: the interface stays the one last saved (auto-save)
void app_ui_restore_saved(App* app); // the tabs and areas back to the saved ones (File > New, as Blender)
void app_prefs_apply(App* app, const Prefs* p);
bool app_prefs_revert(App* app);
bool app_prefs_save_user_default(App* app);
bool app_prefs_load_user_default(App* app);
void app_prefs_load_factory(App* app);
void app_prefs_tick(App* app);       // saves changed preferences, runs the autosave timer
void app_apply_scale(App* app);      // ui_scale from dpi_scale and the preference; restyles the UI
bool app_autosave_now(App* app);
void app_recover_autosave(App* app);
// Opens a recovered file (the autosave, the scene saved at a crash) as an untitled, unsaved scene.
bool app_recover_file(App* app, const char* path);

// ui.c / ui_theme.c (ui.h has the theme and the widgets)
void ui_init(App* app);              // icon atlas and style, after the ImGui context exists
void ui_setup_style(App* app);
// Places the editors and returns the 3D viewport rectangle (UI pixels).
void ui_layout(App* app, float* vx, float* vy, float* vw, float* vh);
void ui_draw(App* app);
// Navigation gizmo and its buttons (top-right of the viewport). Returns true when the click was consumed;
// start_nav is set when a drag should start (NAV_ORBIT, NAV_PAN or NAV_ZOOM).
bool ui_nav_gizmo_click(App* app, float mx, float my, int* start_nav);
bool ui_nav_gizmo_hit(App* app, float mx, float my);  // over the navigation gizmo or its buttons (nothing is done)
// The shading pie (Z) and the active object's gizmos (ui_overlays.c).
typedef enum PieKind { PIE_SHADING = 0, PIE_MODES, PIE_ANIM, PIE_ANIM_KEYTYPE, PIE_ANIM_INTERP, PIE_ANIM_HANDLES } PieKind;
void ui_shading_pie_open(App* app, float x, float y);
// Ctrl+Tab: Blender's mode pie (VIEW3D_MT_object_mode_pie): the active object's modes around the mouse. Nothing when the
// object has only Object Mode.
bool ui_mode_pie_open(App* app, float x, float y);
int ui_mode_pie_modes(App* app, int* modes, int cap); // the modes it shows, in Blender's order
bool ui_object_gizmo_click(App* app, float mx, float my);
void ui_toggle_maximize_area(App* app); // the 3D viewport fills the window (Ctrl+Space)
void ui_cycle_workspace(App* app, int dir);
bool ui_menu_open(void); // a menu, popup or dropdown is open: arrows navigate it, the keymap waits
void ui_area_set_editor_under_mouse(App* app, int editor); // Shift+F-keys: the area (or floating window) under the mouse
void ui_favorites_open(App* app);   // Q: Quick Favorites of the editor under the mouse
void ui_search_menu_open(App* app); // F3: search every command
void ui_input_new_frame(App* app);  // ui_input.c: right after igNewFrame
void ui_input_end_frame(App* app);  // after ui_draw
void ui_input_shutdown(void);
const char* ui_shortcut(App* app, int action); // current binding of a KmAction, for menus and tooltips

// input.c
void input_handle(App* app);
void input_touch_leftover(App* app); // after ui_draw: a touch gesture nothing took scrolls the panel under it
void input_tool_last(App* app);              // the tool that was active before the current one (Maya's Y)
void input_box_begin(App* app);              // B: the next left drag is a selection box
void input_lasso_begin(App* app);            // the next left drag draws a lasso
void input_circle_begin(App* app);           // C: the circle selection (menus and the touch bar call it too)
float input_circle_radius(const App* app);   // its radius in screen pixels (drawn by ui.c)
// Film > Transparent (app.c): the render has transparent pixels (render_alpha; not through the compositor), and its
// straight color (shown / alpha, malloc'd) for the files and the window
bool app_render_film_alpha(const App* app);
// The alpha of the image the render shows and saves (1 per pixel, top row first), NULL when it is opaque: the
// composite's own alpha once the compositor has it (M5a), else the render's with Film > Transparent.
const float* app_render_shown_alpha(const App* app);
float* app_render_straight(const App* app, const float* shown);
bool input_action(App* app, int action); // KmAction pressed this frame (keymap, Emulate Numpad)
void app_mark_edge_value(App* app, bool bweight, float v); // Ctrl+E: crease / bevel weight of the selected edges
