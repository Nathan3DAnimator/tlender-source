// Mechanical rig presets (sugestão #92; Add > Armature > Mecânico): ready rigs for what is not natural to rig by hand,
// built from the rig primitives (constraints, drivers, Spline IK) with simple meshes on them, at a point:
// - Piston: two controls (CTRL-base, CTRL-end); the cylinder and the rod aim at each other (Damped Track), so moving
//   either end extends and turns the piston.
// - Gears: three gears in mesh; turning gear_1 about its axle (its Y axis) turns the others by drivers with the teeth
//   ratio (and the opposite direction), as gears do.
// - Chain: links along a Spline IK through four controls (CTRL-chain_1..4), every other link turned 90 degrees.
// - Cable: a tube deformed by a bone chain on a Spline IK through three controls (start, middle, end).
#pragma once
#include "scene.h"

typedef enum MechPreset { MECH_PISTON = 0, MECH_GEARS, MECH_CHAIN, MECH_CABLE, MECH_COUNT } MechPreset;

const char* mech_preset_name(int preset);        // msgid
const char* mech_preset_description(int preset); // msgid
// The armature object (its parts are its children), -1 without memory.
int scene_add_mech_rig(Scene* s, int preset, vec3 at);
// Gears: the teeth of gear i (0..2) and its pitch radius (the rig's driver ratios come from them).
int mech_gear_teeth(int i);
float mech_gear_radius(int i);
