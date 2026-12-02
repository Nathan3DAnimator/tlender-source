// Render layers (Blender's View Layers with their collections' Exclude / Holdout, and the passes a tracked shot needs):
//   - each layer renders a part of the scene: collections excluded or held out (cut out of the image: the objects
//     behind them go too), and a mode: Everything, Only the objects (the CG with an alpha, the shadow catchers held
//     out), Only the shadow (the catchers' shadow as a matte), Ambient occlusion;
//   - the passes are computed on the CPU by rays over the scene's triangles (no kernel change: they follow the
//     render's camera exactly): the objects' matte (antialiased: one ray per pixel, 16 where the object under it
//     changes), the shadow catchers' shadow (the light reaching them with the other objects present over the light
//     without them: every lamp sampled for soft shadows, the sky by the ambient occlusion of the other objects),
//     the catchers' matte and an ambient occlusion pass.
// The compositor's Render Layers node gives them (compositor.h: CompPasses), and Tracking Composite mixes them with
// the footage. No UI here (also in the tests).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "render.h"

#define TL_VIEW_LAYERS 16
#define TL_VIEW_LAYER_COLLS 32

typedef enum ViewLayerMode {
    VL_MODE_ALL = 0,     // everything, as the scene is
    VL_MODE_OBJECTS = 1, // the objects only: transparent background, shadow catchers held out
    VL_MODE_SHADOW = 2,  // the shadow on the catchers only (black with the shadow as alpha)
    VL_MODE_AO = 3,      // ambient occlusion
    VL_MODE_COUNT
} ViewLayerMode;

// per collection (Blender's LayerCollection flags; VLC_HIDE: the eye, Hide in Viewport)
enum { VLC_EXCLUDE = 1, VLC_HOLDOUT = 2, VLC_INDIRECT = 4, VLC_HIDE = 8 };

typedef struct ViewLayerColl {
    char name[64];
    uint8_t flags;
} ViewLayerColl;

typedef struct ViewLayer {
    char name[64];
    bool use;              // rendered by Render Layers (Blender's use)
    uint8_t mode;          // ViewLayerMode
    bool transparent;      // film transparent (the alpha is the objects' matte)
    ViewLayerColl colls[TL_VIEW_LAYER_COLLS];
    int coll_count;
    int samples;           // 0: the scene's
} ViewLayer;

typedef struct ViewLayers {
    ViewLayer layers[TL_VIEW_LAYERS];
    int count;
    int active;            // the one F12 renders and the compositor shows
    // pass settings
    int ao_samples;        // rays per pixel (16)
    float ao_distance;     // meters (1)
    int shadow_samples;    // per lamp (8)
    int matte_aa;          // samples per edge pixel side (4: 16 rays)
    // Cryptomatte (cryptomatte.h, M5b): the ID passes the multilayer EXR carries
    uint8_t crypto;        // bit per CryptoKind: object 1, material 2, asset 4
    int crypto_levels;     // (id, coverage) pairs per pixel (6; 2 to 10)
    bool deep_exr;         // P5 (deep_exr.h): a "<name>_deep.exr" beside every EXR saved
    bool pass_volume;      // S36: the Volume pass (the media seen from the camera, apart from the rest of the image)
} ViewLayers;

struct Scene;

ViewLayers* view_layers_ensure(struct Scene* s); // the default "ViewLayer" on first use
void view_layers_default(ViewLayers* v);
int view_layer_add(ViewLayers* v, const char* name, int mode); // index or -1 (full)
void view_layer_remove(ViewLayers* v, int index);
// The flags a layer gives a collection (by name; 0 when not listed).
uint8_t view_layer_coll_flags(const ViewLayer* l, const char* coll);
void view_layer_set_coll_flags(ViewLayer* l, const char* coll, uint8_t flags);
// The objects a layer renders and holds out: sets Object.rl_excluded / rl_holdout on every object (runtime; render
// builds read object_renders). layer NULL: none (everything back as the scene is).
void view_layer_apply(struct Scene* s, const ViewLayer* l);
// The active layer is what the collections show: Collection.exclude / hide (the Outliner's checkbox and eye) are the
// active layer's Exclude and eye. view_layers_store_colls copies them into the active layer's flags (before saving or
// switching); view_layer_set_active stores, switches and loads the new layer's into the collections (Blender's view
// layer selector); view_layer_remove_at removes a layer (the active one: the next becomes active first).
void view_layers_store_colls(struct Scene* s);
void view_layer_set_active(struct Scene* s, int index);
void view_layer_remove_at(struct Scene* s, int index);
// The default layers of a tracked shot (Blender-like presets): Everything, Characters (objects only), Shadow.
void view_layers_tracking_presets(ViewLayers* v);

// --- Passes ---------------------------------------------------------------------------------------------------------
typedef struct RlPasses {
    int w, h;
    float* object_matte;  // 1 per pixel (top row first): coverage of the rendered objects that are not catchers
    float* catcher_matte; // coverage of the shadow catchers
    float* shadow;        // 1 = unshadowed, 0 = fully shadowed by the objects (catchers only; 1 elsewhere)
    float* ao;            // 1 = open
    float* depth;         // camera z distance (1e10 at the background)
} RlPasses;

enum { RLP_OBJECT_MATTE = 1, RLP_CATCHER_MATTE = 2, RLP_SHADOW = 4, RLP_AO = 8, RLP_DEPTH = 16, RLP_ALL = 31 };

// Computes the asked passes for the scene camera at w x h (the render's camera: render_camera_from_scene), with the
// active layer's holdouts and exclusions applied by the caller. False without memory / camera.
bool render_layers_passes(const struct Scene* s, int w, int h, uint32_t which, const ViewLayers* settings,
                          volatile int* cancel, RlPasses* out);
void rl_passes_free(RlPasses* p);
// The same from an explicit camera (the tests).
bool render_layers_passes_cam(const struct Scene* s, const RenderCamera* cam, uint32_t which,
                              const ViewLayers* settings, volatile int* cancel, RlPasses* out);
