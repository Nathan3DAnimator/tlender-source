// Ready-made fire, smoke and explosion effects (no UI: ui_smoke.c lists them in Add > Simulation and Quick Effects).
// Each preset is a domain (a Volume object simulating) with its settings, an emitter (a mesh primitive whose shape is
// the exact primitive: EmberGen's Node_Shape_Primitive, or the selected objects for the quick effects) and the
// domain's material (the Fire, Smoke or Explosion volume node with the preset's fire colors). The names follow
// EmberGen's presets (candle_flame, fire_torch, aerial_explosion...), recreated with the same intent: no file of
// EmberGen is used.
#pragma once
#include <stdbool.h>

#include "math3d.h"

struct Scene;

typedef enum SmokeKind { SMOKE_KIND_SMOKE = 0, SMOKE_KIND_FIRE = 1, SMOKE_KIND_EXPLOSION = 2 } SmokeKind;

typedef struct SmokePresetDef {
    const char* id;            // EmberGen's preset it recreates ("candle_flame")
    const char* name;          // msgid ("Vela")
    const char* hint;          // msgid
    int kind;                  // SmokeKind: the material and the icon
    vec3 domain;               // size (m)
    float emitter_height;      // the emitter's center above the domain's bottom (m)
    int shape;                 // SmokeShape of the emitter (a mesh primitive with that shape)
    vec3 emitter_scale;        // of the unit primitive (m)
    const char* domain_params; // smoke_domain_set_params over the defaults
    const char* emitter_params; // smoke_object_set_params over the defaults (emit=1)
} SmokePresetDef;

int smoke_preset_count(void);
const SmokePresetDef* smoke_preset_at(int i);
int smoke_preset_find(const char* id);

// Adds the preset with its emitter at `at` (the domain's bottom a little below): returns the domain's object index,
// the emitter in *emitter (may be NULL). The domain ends up selected and active. -1 without memory.
int smoke_preset_apply(struct Scene* s, int preset, vec3 at, int* emitter);

// Blender's Quick Smoke / Quick Fire and an explosion: the given objects (meshes and curves) become emitters and a
// domain is added around them (their bounds, grown as Blender does), with the material of the kind. -1 when none.
int smoke_quick_effect(struct Scene* s, int kind, const int* objects, int count);

// S31, the magic trail: the given objects (meshes and curves) leave a glowing trail behind them as they move. They
// become emitters of a cool, quick-fading fire (the magic colors) and a domain is added around their whole path over
// the scene's frame range (the animation is evaluated along it and put back). -1 when none.
int smoke_magic_trail(struct Scene* s, const int* objects, int count);

// A material for a domain: the kind's volume node (Fumaça / Fogo / Explosão) with the fire colors.
int smoke_material_new(struct Scene* s, int kind, int fire_color);
