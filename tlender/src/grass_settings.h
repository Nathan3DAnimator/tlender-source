// The settings of a Grass Field modifier (grass.h): plain data kept in the modifier stack (modifier.h's union), so the
// undo, duplicating, copy and paste and the .tlend lines (modifier_params.c, Blender-style names) carry them as they are.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TL_GRASS_NAME_LEN 64 // = TL_MOD_NAME_LEN (modifier_params.c's PK_STR writes that much)

typedef enum GrassInteract {
    GRASS_INTERACT_ALL = 0,       // every visible mesh object above the field bends it (a character walking through)
    GRASS_INTERACT_COLLIDERS = 1, // only objects with Collision or a rigid body
    GRASS_INTERACT_NONE = 2,
} GrassInteract;

typedef struct GrassSettings {
    uint32_t uid;          // links the modifier to its runtime (roots, wind, the trampled grid); unique per field
    int seed;              // 0
    float density;         // blades per m^2 of the surface (800)
    float height;          // m (0.28)
    float height_random;   // 0..1: shorter blades (0.5)
    float width;           // blade width at the root (m) (0.006)
    float tip_width;       // the tip's width as a share of the root's (0: pointed)
    float bend;            // rest lean, 0..1 (0.3)
    float bend_random;     // 0..1 (0.6)
    float color_root[3];   // linear (0.03, 0.09, 0.015)
    float color_tip[3];    // (0.16, 0.32, 0.05)
    float color_random;    // 0..1: per blade value and hue (0.3)
    float dry;             // share of the field in dry patches, 0..1 (0.15)
    float dry_color[3];    // (0.42, 0.36, 0.14)
    float patch_scale;     // size of the dry patches and of the density's clumps (m) (5)
    float clumping;        // 0..1: density in clumps (0.25)
    char vgroup[TL_GRASS_NAME_LEN]; // density (and height) by a vertex group ("" none)
    char image[TL_GRASS_NAME_LEN];  // density by an image's red channel on the UVs (a scene image name, "" none)
    bool invert_mask;
    // Wind: the field's own breeze plus the scene's force fields (physics.h: Wind, Vortex, Turbulence...)
    float wind_speed;      // own breeze (m/s) (2.5)
    float wind_direction;  // radians around Z, 0 = +X (0.6)
    float wind_response;   // to the force fields' wind (1)
    float gust;            // gusts traveling with the wind, 0.. (0.7)
    float gust_scale;      // gust size (m) (7)
    float sway;            // each blade's own sway (0.35)
    // Interaction: objects that pass bend the grass, which stands back up
    uint8_t interact;      // GrassInteract (ALL)
    float recover;         // seconds to stand back up (2)
    float push_margin;     // m around an object that still bends (0.08)
    // Level of detail (per view): full density up to lod_distance, then (lod_distance / d)^lod_falloff; fewer
    // segments farther; the blades left wider so the field keeps its cover
    float lod_distance;    // m (20)
    float lod_falloff;     // 1
    float max_distance;    // m: no grass beyond (400)
    int segments;          // segments of the nearest blades (5)
    float max_blades;      // millions of blades per view at most (8)
    float render_budget;   // render: millions of triangles at most (10)
    float render_lod;      // render: the LOD distance multiplier (2: twice as far at full density)
    float roughness;       // 0.6
    float translucency;    // 0..1 (0.35): light through the blades
    char material[TL_GRASS_NAME_LEN]; // the render's material by name ("": one made from the colors above)
    bool shadows;          // cast shadows in the viewport (Solid's shadow) (true)
    bool show_viewport;    // the blades in the viewport (true)
} GrassSettings;

void grass_settings_defaults(GrassSettings* g);
uint32_t grass_new_uid(void);
