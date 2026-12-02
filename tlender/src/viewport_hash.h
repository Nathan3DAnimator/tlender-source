#pragma once
// The Rendered viewport's change detection (app_viewport_render_tick in app.c): a hash of everything in the scene that
// changes the rendered image, split in parts so a restart can say why (TLENDER_VIEWPORT_LOG), and the rules of the
// progressive passes (coarse pixels after a change, halved down to 1). No UI and no GPU: the tests drive the same rules.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct Scene;
struct View3D;
struct RenderCamera;

typedef enum VpHashPart {
    VPH_SETTINGS = 0, // render settings (not the display ones: exposure, view transform, look, gamma)
    VPH_OBJECTS,      // type, transform, color, visibility, slots of every object
    VPH_MESHES,       // revisions, the deformed copy's serial, the first positions
    VPH_HAIR,         // hair settings, guides and the dynamics' shapes
    VPH_COLLECTIONS,  // what the instanced collections hold
    VPH_LIGHTS,       // lighting_render_hash (the live mix leaves out what it remixes)
    VPH_MATERIALS,    // node trees: values, properties, links, images
    VPH_WORLD,        // the World's tree and sampling
    VPH_PARTICLES,    // particle systems and their runtime keys
    VPH_SIMS,         // what the simulations show (sim_display_key) and the grass' wind
    VPH_FRAME,        // the current frame (animation)
    VPH_SETTINGS_KD,  // render settings that only change kernel data (bounces, filter...): render_settings_struct_key
    VPH_AUX,          // objects without geometry (lights, cameras, empties): their transforms and the rest
    VPH_RAIN,         // the rain's settings, map revision, levels and the frame it shows (its header in kernel data)
    VPH_COUNT
} VpHashPart;

// Per object, what moved (the log names the first object that changed)
typedef enum VpObjPart { VPO_XFORM = 0, VPO_MESH, VPO_DEFORM, VPO_HAIR, VPO_OTHER, VPO_COUNT } VpObjPart;

typedef struct VpHash {
    uint64_t total;
    uint64_t part[VPH_COUNT];
    // per object VPO_COUNT hashes and per material one, filled only when `detail` is set (the log asks for them)
    bool detail;
    uint64_t* obj;
    int obj_count, obj_cap;
    uint64_t* mat;
    int mat_count, mat_cap;
} VpHash;

// mesh_xforms false: without the transforms of the objects whose triangles a move only carries (meshes, curves; the
// Real-Time engine refits them instead of converting the scene again) and without the frame unless particles need it.
// live_mix: the Lighting workspace's live mix (lighting_render_hash leaves the remixed values out). `out` may be NULL.
uint64_t vp_scene_hash(const struct Scene* s, bool live_mix, bool mesh_xforms, VpHash* out);
void vp_hash_free(VpHash* h);
void vp_hash_copy(VpHash* dst, const VpHash* src); // dst keeps its arrays (grown)
const char* vp_hash_part_name(int part);
const char* vp_obj_part_name(int part);

// Writes into buf why `now` differs from `before` ("mesh: Cube deform", "frame", ...); "" when equal.
void vp_hash_diff(const struct Scene* s, const VpHash* before, const VpHash* now, char* buf, size_t cap);

// Coarsest pixel size worth starting a pass at: one sample and its display fit `budget` seconds (10 ms in the app).
// sample_cost / show_cost: learned seconds per pixel (0 = unknown). Halved after each pass down to 1.
int vp_divider(double sample_cost, double show_cost, int width, int height, double budget);

// --- The log (TLENDER_VIEWPORT_LOG=1 writes viewport_log.txt in the current folder; any other value is the path) ---
FILE* vp_log_file(void); // NULL when off
void vp_log(const char* fmt, ...);

// The Rendered viewport's camera: the 3D view at its framebuffer size (orthographic views start far behind).
void vp_camera_from_view(const struct View3D* v, struct RenderCamera* cam);
// The Rendered viewport's pixel size from the preference (Prefs.pixel_size: 0 automatic, 1, 2, 4, 8): automatic is 1
// (2 on a display scaled 175% or more, as Blender on a high-DPI one), and 3 on the CPU.
int vp_pixel_size(int pref, float dpi_scale, bool gpu);
// The job's resolution: the viewport's divided by the pixel size.
void vp_job_resolution(struct RenderCamera* cam, int pixel_size);

// Simulations stepping toward the scene frame in the background (app_sim_tick, a slice per UI frame) change what the
// scene shows with every slice: a scene restart waits until a second has passed since the last one (true = hold it).
bool vp_hold_scene_restart(bool sims_busy, double seconds_since_scene_restart);

// --- Fluidity: what a change of the scene takes (app.c's viewport_tick) ---
// From the job's parts and the scene's now: 0 nothing, RPATCH_* bits (render.h) the job's kernel data can take
// (gpu_render_patch: lights, materials of the same shape, a World of one color, bounces...), or VP_UPDATE_REBUILD (a new
// job: the triangles, hair, particles, simulations or the settings that make the kernel).
#define VP_UPDATE_REBUILD 0x80000000u
unsigned vp_update_kind(const uint64_t before[VPH_COUNT], const uint64_t now[VPH_COUNT]);
// While the user drags (a slider, a transform: `interacting`), a new job that took build_cost seconds waits until the UI
// has had four times that since the last one ended (at least 1/4 s): true = hold it. The UI stays fluid, the image catches
// up every so often and at once when the drag ends. Before, every frame of the drag rebuilt the scene on the UI's thread.
bool vp_hold_rebuild(bool interacting, double build_cost, double since_last_build_end);
