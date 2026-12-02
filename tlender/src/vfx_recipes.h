// S32 (plan part 14): one-click VFX recipes. Each one makes a whole shot with what the program already has (fire and
// smoke, the liquids, the ocean, fracture and glue with its debris chips, the rigid bodies): the effect, a ground where
// it needs one, a light when the scene has none, the scene's camera framing it and the frame range, so it plays and
// renders as it is. Add > Simulation > VFX Recipes (ui_vfx_recipes.c).
//
// The F2 versions: the explosion's debris are the fracture's pieces and chips, the building falls by its glue giving way
// under its own weight with an impact dust ring; the full versions (fracture by material on impact, automatic debris
// and dust from the destruction: plan items S24 and S25) come in F4.
#pragma once
#include <stdbool.h>

#include "math3d.h"

struct Scene;

typedef enum VfxRecipe {
    VFX_EXPLOSION_DEBRIS = 0, // a ground explosion that throws a concrete block in pieces (fire light on)
    VFX_BUILDING_COLLAPSE,    // a fractured building whose glue gives way, a dust ring at its base
    VFX_SEA_PARTS,            // the sea parts: two walls push a pool's water aside and open a dry corridor
    VFX_FIRE_COLUMN,          // a tall column of fire with a turbulent front (fire light on)
    VFX_BOAT_OCEAN,           // a boat crossing an ocean to the horizon, its wake behind it
    VFX_RECIPE_COUNT
} VfxRecipe;

const char* vfx_recipe_name(int recipe); // msgid
const char* vfx_recipe_tip(int recipe);  // msgid
// True for the recipes whose full version needs plan items of F4 (S24 fracture by material, S25 automatic debris)
bool vfx_recipe_partial(int recipe);
// Makes the recipe at `at` (the ground's centre): returns the main object (the effect's domain, the ocean, the
// building's first piece...) or -1 with a message. The scene's first camera is moved to frame it (one is added when
// there is none); the frame range is set to the recipe's. The simulations are reset (sim_reset_all) inside: a caller
// must not reset them again after (the explosion's pieces get their start speed after the reset).
int vfx_recipe_build(struct Scene* s, int recipe, vec3 at, char* err, int cap);
// The recipe's frames (1..n): how long it plays
int vfx_recipe_frames(int recipe);
