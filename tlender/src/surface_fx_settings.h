// The settings of the Burn and Wet Layer modifiers (burn.h, wetlayer.c): plain data kept in the modifier stack
// (modifier.h's union), so the undo, duplicating, copy and paste and the .tlend lines (modifier_params.c) carry them.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SFX_NAME_LEN 64

// What happens to the burnt part: it chars and keeps its shape (wood, a log, a chair), or it is consumed like paper
// (a glowing rim eats it away, the edge curling, until nothing is left).
typedef enum BurnMode { BURN_MODE_CHAR = 0, BURN_MODE_CONSUME = 1 } BurnMode;

// Where the fire starts (bits)
typedef enum BurnSource {
    BURN_SRC_OBJECT = 1,  // around an object (an empty, a torch, a match): every frame it is near, it ignites
    BURN_SRC_GROUP = 2,   // the vertex group: weight above one half ignites at the start
    BURN_SRC_FIRE = 4,    // the flames of the smoke domains (fire simulations) ignite what they touch
    BURN_SRC_SPREAD = 8,  // the embers of other burning objects ignite what is close
} BurnSource;

typedef struct BurnSettings {
    uint32_t uid;               // links the modifier to its runtime (unique per modifier)
    uint8_t mode;               // BurnMode
    uint8_t sources;            // BurnSource bits (object | group | fire | spread)
    bool emit_fire;             // the burning front feeds the smoke domains (fuel, heat, flame, smoke)
    bool layer;                 // the burnt look (the Burnt node) laid over the object's materials
    bool remove_faces;          // consume: the faces burnt away leave the mesh (else only the material cuts them out)
    char ignite_object[SFX_NAME_LEN]; // BURN_SRC_OBJECT
    char ignite_group[SFX_NAME_LEN];  // BURN_SRC_GROUP
    char fuel_group[SFX_NAME_LEN];    // vertex group: fuel per vertex (0 does not burn; "" all burns)
    float ignite_radius;        // m around the ignition object (0.15)
    float speed;                // m/s of the front over the surface (0.06)
    float upward;               // 0..1: the fire climbs (faster upward, slower downward), 0.6
    float fuel;                 // seconds a point keeps burning after it ignites (3)
    float ember_width;          // m: the glowing band behind the front (0.04)
    float noise;                // 0..1: an irregular front (speed varies over the surface), 0.5
    float noise_scale;          // m: size of the irregularity (0.2)
    float char_color[3];        // the charred color of the layer
    float scorch_color[3];      // the browned ring before the char
    float ember_temperature;    // K at the front (1450: orange to yellow-white where it is hottest)
    float ember_strength;       // emission of the embers (6)
    float consume_delay;        // consume: seconds after igniting that a point is burnt away (1.2)
    float curl;                 // consume: m the burning edge curls up and in (0.03)
    float fire_amount;          // what the front emits into the smoke domains (1)
    float catch_distance;       // m: points this close to another object's embers catch (0.06)
    float fire_threshold;       // smoke flame above it ignites (0.25)
    float wet_resist;           // 0..1: the wetness attribute slows, then stops the fire (1)
    float edge_noise;           // the layer's broken-up char and burnt edge (0.4)
    int frame_start, frame_end; // the fire burns in [start, end] (it stays as it was after the end)
} BurnSettings;

typedef struct WetLayerSettings {
    uint32_t uid;
    char material[SFX_NAME_LEN];  // the wet material drawn over where it is wet ("" = the built-in water film)
    char attribute[SFX_NAME_LEN]; // where the wetness comes from ("wetness": the liquids write it)
    float strength;               // multiplies the attribute (1)
    float amount;                 // 0..1 wet everywhere (rain, a soaked object), 0
    float dry_time;               // seconds to dry after the water left (0: follows the attribute as it is), 6
    float darken;                 // the built-in film darkens the surface under it (0.45)
    float roughness;              // of the film (0.06)
    float tint[3];                // the water's color (1, 1, 1: clear; brown for muddy water)
    float edge;                   // softness of the wet edge (0.15)
    float noise;                  // breakup of the wet edge (0.35)
    float noise_scale;            // 8
} WetLayerSettings;
