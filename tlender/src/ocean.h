// S15 (plan part 14): the ocean. A Liquid modifier of role Ocean (liquid_settings.h, the ocean_* settings) makes its
// object's evaluated mesh a sea surface to the horizon: Tessendorf's FFT ocean ("Simulating Ocean Water", 2001) over a
// periodic tile, from a wave spectrum (Phillips; Pierson-Moskowitz and JONSWAP from the wind, with the depth's
// dispersion), choppy waves (the horizontal displacement), foam where the surface folds (the Jacobian of the
// displacement), on a polar grid around the camera whose rings grow geometrically to the horizon, sampled from a mip
// chain of the tile so far waves are averaged instead of aliased (the LOD). The liquid effectors that move at the sea's
// level leave a wake: the Kelvin pattern of a moving pressure point (the stationary phase of each past position's
// waves, so a curved path bends it) and a band of turbulent foam behind them. A liquid domain marked "tank in the ocean"
// (a flattened FLIP tank) cuts a hole in the ocean, which goes flat toward its edges.
//
// Stateless in time (the FFT is evaluated at the frame's time), computed on the CPU in a few milliseconds; the mesh gets
// the "foam" point attribute (mesh_attr.h, the Water with Foam material reads it) and "velocity" (the orbital motion).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "liquid_settings.h"
#include "math3d.h"

struct Scene;
struct Mesh;

typedef enum OceanSpectrum { OCEAN_PHILLIPS = 0, OCEAN_PIERSON_MOSKOWITZ = 1, OCEAN_JONSWAP = 2, OCEAN_SPECTRUM_COUNT } OceanSpectrum;

void ocean_settings_defaults(LiquidSettings* ls);
const char* ocean_spectrum_name(int spectrum); // msgid

// --- The tile (tests, the mesh) -------------------------------------------------------------------------------------
typedef struct OceanTile {
    int n;               // samples per side (power of two)
    float size;          // m
    float time;          // s
    // n * n each, row-major (x fastest), world units: height (m), displacement (m), the Jacobian of (x + D)
    float *h, *dx, *dy, *jac;
    float *vz;           // the height's time derivative (m/s): the orbital velocity's vertical part
    // the mip chain: level l has n >> l samples per side (level 0 = the arrays above)
    int levels;
    float* mip[4][16];   // [h, dx, dy, foam][level] (level 0 aliases the arrays; foam = clamp of the Jacobian)
    // the spectrum's amplitudes h0(k) (complex, n * n) and the frequencies, kept between frames of the same settings
    float* h0;
    float* omega;
    uint64_t key;
} OceanTile;

// The tile at `time` seconds for the settings (the spectrum is made again only when it changed). False without memory.
bool ocean_tile_eval(OceanTile* t, const LiquidSettings* ls, float gravity, float time);
void ocean_tile_free(OceanTile* t);
// Bilinear (periodic) sample of a mip level at world x, y: height, displacement x / y, foam
void ocean_tile_sample(const OceanTile* t, int level, float x, float y, float out[4]);
// The same between two levels for a footprint of `width` m (trilinear: waves shorter than the footprint averaged out)
void ocean_tile_sample_lod(const OceanTile* t, float width, float x, float y, float out[4]);
// The significant wave height (4 x the height's standard deviation) of the tile
float ocean_tile_hs(const OceanTile* t);
// Pierson-Moskowitz's significant wave height for a wind of U m/s (0.21 U^2 / g)
float ocean_pm_hs(float wind, float gravity);

// --- The wake of one moving object (tests, the mesh) -------------------------------------------------------------------
typedef struct OceanWakePath {
    int count;           // samples, newest first (age i / fps)
    float fps;
    vec3* pos;           // world positions
    float width;         // the object's width (m): the foam band and the amplitude
    bool bounded;        // lo / hi hold the box the wake stays in (points outside get nothing)
    float lo[2], hi[2];
} OceanWakePath;
// The wake's height (m) and foam (0..1) at world (x, y) from a path (strength in m, the foam's life in s)
void ocean_wake_at(const OceanWakePath* p, float strength, float foam_life, float gravity, float x, float y, float* height, float* foam);

// --- The scene ----------------------------------------------------------------------------------------------------------
// liquid.c's evaluation calls it for every Liquid modifier of role Ocean: the object's evaluated mesh becomes the sea.
void ocean_evaluate(struct Scene* s, int modifier);
// The scene's oceans' runtime is dropped (scene freed)
void ocean_scene_freed(const struct Scene* s);
typedef struct OceanStats {
    int verts, faces;
    int wakes;           // objects leaving a wake
    int tanks;           // liquid domains cut out of it
    float hs;            // significant wave height of the tile (m)
    double ms_fft, ms_mesh, ms_wake, ms_total; // the last evaluation (wall clock)
} OceanStats;
bool ocean_stats(const struct Scene* s, int object, OceanStats* out);
// Liquid > Ocean: a plane at `at` with the Ocean modifier and the Water with Foam material; returns the object or -1
int ocean_add(struct Scene* s, vec3 at);
// Liquid > Boat on the Ocean: the ocean, a boat (a liquid effector at the sea's level) crossing it at 8 m/s over frames
// 1..240 and, with `tank`, a flattened FLIP tank (30 x 12 m, 2.6 m deep, water to the sea's level, whitewater on the
// GPU and the foam shader) on its path: the ocean leaves a hole for it and goes flat at its edges. Returns the ocean.
int ocean_boat_scene(struct Scene* s, vec3 at, bool tank);
