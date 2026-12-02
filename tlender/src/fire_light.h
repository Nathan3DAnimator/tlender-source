// S11: fire as a light source in the Real-Time engine. The emission of a Volume object (fire, an explosion, any volume
// material that emits) is summed into a few point lights (sphere lights of the cluster's size) that the engine lights
// the scene with: surfaces, the fog and the smoke itself. The path tracers need none: their paths meet the emission.
//
// Off by default, per Volume object (SmokeDomain.fire_light: the lights' gain, 0 = off; fire_light_count: how many).
// The lights are made by the engine's conversion (rt_scene.c evaluates the volume's material with the shared kernel
// over a lattice of its box); this file has what needs no kernel: the clustering of the emission samples.
#pragma once
#include <stdbool.h>

#include "math3d.h"

#define FIRE_LIGHT_MAX 8        // lights of one volume at most
#define FIRE_LIGHT_SCENE_MAX 16 // and of a scene

typedef struct FireLight {
    vec3 pos;       // world
    float radius;   // m: the cluster's spread (the light is a sphere of this radius: soft shadows)
    vec3 intensity; // radiant intensity per channel (W/sr in the renderer's units): the sum of emission x volume
    int object;     // the Volume object
} FireLight;

// Up to k lights from n emission samples (world positions, emission x volume per channel): k-means over the positions
// weighted by the samples' luminance (seeds: the brightest sample, then the ones farthest from the seeds so far).
// min_radius: the smallest sphere (a sample's own size). Returns how many lights were made (0 without emission).
int fire_lights_cluster(const vec3* pos, const vec3* rgb, int n, int k, float min_radius, int object, FireLight* out);
