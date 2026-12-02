// A scene inside another (the scenes of the file: scene_set.h). The live scene A lists the scenes it shows
// (Scene.embeds); each embed shows a scene B of the same file in one of a few ways, chosen in one place (Properties >
// Scene > Embedded scenes):
//   - Instance: B's objects inside A with a transform (B space -> A space), at the world origin, at an object of A
//     (it follows it) or pinned to A's camera (B seen from A's camera as B's camera sees it). They are drawn in the 3D
//     view, lit by A and rendered by every engine with A (they join A's render scene: scene_embed_begin_render).
//   - Background (the "Set" scene): B rendered as a layer behind A, with its own World and lights (A's film made
//     transparent, then A over B); the view shows B in place.
//   - Overlay (UI): B rendered as a layer over A (a HUD, a logo, a picture in picture), with its own World and lights
//     and an opacity; pinned to the camera by default.
//   - Shadow catcher: B's objects join A as shadow catchers (the tracked ground of B takes A's shadows: the view
//     layers' Shadow pass and the compositor's Tracking Composite use them).
//   (The Portal mode of 0.27, mode 4 in a .tlend, was removed: such an embed is dropped on load, notas-dev/portais.md.)
//
// B is parked (nothing of it runs on its own). While an embed shows it, only what the embed needs is made: a view of
// B's evaluated meshes and materials (no copy of their data: B can't change while A is live) and, when the embed
// follows the frame, B evaluated at A's frame. The view's GPU buffers exist only while the 3D view draws them. A scene
// shown by nobody costs nothing.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Scene;
struct Mesh;

#define TL_MAX_EMBEDS 16
#define TL_EMBED_NAME_LEN 64
#define TL_EMBED_DEPTH 4 // a scene embedding scenes that embed scenes, at most this deep (cycles are cut)

typedef enum EmbedMode {
    EMBED_INSTANCE = 0,
    EMBED_BACKGROUND,
    EMBED_OVERLAY,
    EMBED_SHADOW,
    EMBED_MODE_COUNT
} EmbedMode;

// Where the transform starts from (Instance, Background, Overlay, Shadow)
typedef enum EmbedSpace {
    EMBED_SPACE_WORLD = 0,  // A's world origin
    EMBED_SPACE_OBJECT,     // an object of A (follow): it moves, B moves with it
    EMBED_SPACE_CAMERA,     // A's render camera: B as B's camera sees it (B without a camera: at the camera)
    EMBED_SPACE_COUNT
} EmbedSpace;

typedef struct SceneEmbed {
    char name[TL_EMBED_NAME_LEN];       // its label in the list
    uint32_t scene_uid;                 // the scene shown (SceneSlot.uid)
    char scene_name[TL_EMBED_NAME_LEN]; // and its name (a file whose uids changed finds it by the name)
    uint8_t mode;                       // EmbedMode
    uint8_t space;                      // EmbedSpace
    bool enabled;                       // shown at all (the checkbox of the list)
    bool show_viewport, show_render;    // in the 3D views, in renders
    bool animate;                       // B plays with A: evaluated at A's frame + frame_offset
    int frame_offset;
    vec3 loc, rot, scale;               // the transform after the space (Euler XYZ, radians)
    char follow[TL_EMBED_NAME_LEN];     // EMBED_SPACE_OBJECT: the object of A
    float opacity;                      // Background / Overlay layers (1)
} SceneEmbed;

typedef struct SceneEmbeds {
    SceneEmbed items[TL_MAX_EMBEDS];
    int count;
    int active; // the one the list edits
} SceneEmbeds;

const char* embed_mode_name(int mode);   // msgid ("Instância"...)
const char* embed_mode_tip(int mode);    // msgid: one line on what it is for
const char* embed_space_name(int space); // msgid

// --- Data -------------------------------------------------------------------------------------------------------------
void scene_embed_default(SceneEmbed* e, int mode); // the defaults of a mode (Overlay: pinned to the camera)
// A new embed of the slot `slot` of the live scene's set in `s` (the live scene). Returns its index, -1 (full, the
// scene itself, a scene sharing its objects, or a cycle: B already shows A).
int scene_embed_add(struct Scene* s, int slot, int mode);
void scene_embed_remove(struct Scene* s, int index);
// Changes the mode keeping the transform; the space takes the new mode's default when it was the old one's.
void scene_embed_set_mode(SceneEmbed* e, int mode);
int scene_embed_count(const struct Scene* s);
// The scene an embed shows, found in the live scene's set (by uid, then by name). NULL when it is gone.
const struct Scene* scene_embed_source(const struct Scene* live, const SceneEmbed* e);
// B can be shown inside the live scene: another scene of the file, not sharing its objects, not showing the live one
// (directly or through its own embeds).
bool scene_embed_allowed(const struct Scene* live, int slot);
// The matrix from B's space to A's world now (the space, the follow object, the camera). False when its object or camera is missing (identity then).
bool scene_embed_matrix(const struct Scene* live, const SceneEmbed* e, mat4* out);
// What the embeds are now, for the viewport's change hash (their settings, the matrices, B's frame).
uint64_t scene_embed_hash(const struct Scene* live);

// --- Runtime (what the embeds show) -------------------------------------------------------------------------------------
// Brings every shown embed up to date at the live scene's frame (B evaluated when it follows the frame, the views of
// its meshes made or refreshed). Cheap when nothing changed. The app calls it once a UI frame; the render paths call
// it through scene_embed_begin_render.
void scene_embed_update(struct Scene* live);
// The scenes the 3D views draw for the embeds shown in the viewport (B's objects at their matrix in A's world, with
// views of B's meshes owning their own GPU buffers): count, at most cap written. Read only (drawing writes GPU state
// into their meshes).
int scene_embed_view_scenes(struct Scene* live, struct Scene** out, int cap);
// The render scene (F12, the Rendered view, the Real-Time engine): the embeds that join A (Instance, Shadow; final
// false also Background and Overlay, as a preview in place) are put into A's own arrays for a build, at A's address
// (every runtime kept by the scene's address is found), and taken out by scene_embed_end_render. Nested calls are
// counted. Returns whether something was put in.
bool scene_embed_begin_render(struct Scene* live, bool final);
void scene_embed_end_render(struct Scene* live);
// The layers of a final render: the Background embeds (under A) and the Overlay ones (over A) shown in renders.
// Returns the count, the embeds' indices in out.
int scene_embed_layers(const struct Scene* live, int* out, int cap);
// The camera of a layer: A's render camera moved into B's space (B rendered by it lines up with A).
struct RenderCamera;
bool scene_embed_layer_camera(const struct Scene* live, int embed, int w, int h, struct RenderCamera* out);
// Composites a layer image (rgba, linear, premultiplied by its alpha) with A's (rgb + alpha) in place: Background
// under A, Overlay over A, at the embed's opacity. w x h pixels.
void scene_embed_composite(int mode, float opacity, float* a_rgb, float* a_alpha, const float* b_rgba, int w, int h);
// Frees the runtime (the views' GPU buffers through the release hook first). scene_clear and parking call it.
void scene_embed_runtime_free(struct Scene* s);
// The app's GPU release of a view mesh (renderer_release_mesh); NULL (tests): nothing to release.
void scene_embed_set_release(void (*release)(void* user, struct Mesh* m), void* user);
// Statistics of the runtime (tests, the panel): objects and meshes shown, triangles, the last update's time (ms).
typedef struct EmbedStats {
    int embeds_shown, objects, meshes;
    uint32_t tris;
    double update_ms;
    uint32_t rebuilds; // view scenes made again (a change of B, of its frame or of the matrix)
} EmbedStats;
void scene_embed_stats(const struct Scene* live, EmbedStats* out);
