// The World's weather (wave 0.11): wind with gusts and shear, storm clouds and lightning (storm.c; the clouds in
// sky_clouds.c, the lightning in the sky in kernel/kernel_storm.h).
//
// - Storm clouds: cumulonimbus cells (towers from a flat, dark base up to the tropopause, an anvil spreading downwind
//   with the wind at the top, an overshooting top, mammatus pouches under the anvil, a shelf cloud along the gust front
//   ahead of the storm, rain shafts and virga under the base) added to the Sky node's cloud layer. They move with the
//   steering wind; the shear tilts them. Baked with the sky (sky.c), at day and at night (the moon, the lightning).
// - Lightning: strikes at random (a rate and a seed, around the cells) or placed by hand at frames (keys), cloud to
//   ground (a branched channel: the stepped leader coming down, return strokes flickering, the branches lit only by
//   the first) or inside the cloud (only the glow). In the sky the kernel draws the channels and lights the clouds
//   around them by the scene's time; in the scene, lamps the storm moves and dims light the objects in all three
//   engines (their direction gives the shadows').
// - The weather the rain and other systems read: storm_weather (the wind now, gusts included, how stormy it is, the
//   flash now).
//
// Angles: the azimuths and the wind's direction are radians from +X counterclockwise seen from above (the Sky node's
// Wind Direction: the way the wind blows to). Distances in meters from the World's origin (the sky is far: the scene's
// objects are near the origin).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"

struct Scene;

#define STORM_MAX_CELLS 8
#define STORM_MAX_KEYS 64
#define STORM_LAMPS 4      // the scene's lamps: two strikes at once, two lamps along each
#define STORM_SKY_STRIKES 12 // strikes the sky's instruction carries (kernel_sky_types.h STORM_KERNEL_STRIKES)
#define STORM_LAMP_NAME "Raio" // the lamps are "Raio.1" .. "Raio.4"

typedef enum StormStrikeKind { STORM_CLOUD_GROUND = 0, STORM_INTRA_CLOUD = 1 } StormStrikeKind;

// A strike placed by hand (keyed at a frame).
typedef struct StormKey {
    float frame;
    float azimuth;   // radians (see above)
    float distance;  // m
    float intensity; // times the lightning's
    int kind;        // StormStrikeKind
    int seed;        // the channel's shape
} StormKey;

typedef struct StormSettings {
    // Wind (its direction and speed are the Sky node's)
    float gusts;          // 0..1: the gusts' strength (a share of the speed)
    float gust_period;    // s between gusts
    float shear;          // the wind at 10 km over the ground's (1: the same)
    float veer;           // radians the wind turns from the ground to 10 km
    // Storm clouds
    bool cells;
    int cell_count;       // 1: a single cell; more: a line of cells across the storm's motion
    int seed;
    float distance, azimuth; // the main cell (m, radians)
    float radius;         // m: the main cell's tower
    float base, top;      // m: its flat base and the tropopause (the anvil's top)
    float spread;         // m between the cells of a line
    float intensity;      // 0..1: how mature the storm is (taller, denser, more rain and lightning)
    float darkness;       // 0..1: the base's darkness
    float definition;     // 0..1: sharp, defined edges (0: soft, wispy)
    float motion;         // share of the steering wind the cells move with
    bool anvil;
    float anvil_size, anvil_thickness; // m: its reach downwind and its depth
    bool overshoot;       // the dome above the anvil over the updraft
    bool shelf;
    float shelf_size, shelf_height; // its reach along the gust front (times the radius) and its lowest edge (m)
    bool mammatus;
    float mammatus_size, mammatus_depth; // m: the pouches' width and how far they hang
    bool shafts;
    float shaft_density;  // 0..: rain curtains under the base
    float shaft_width;    // times the radius
    float virga;          // 0..1: the share of the height the rain evaporates in before the ground (virga)
    // Lightning
    bool lightning;
    bool random;          // strikes at random (rate and seed); keys always strike
    float frequency;      // strikes per minute
    int lseed;
    float ic_share;       // 0..1: share inside the cloud
    float lintensity;     // the channel's and the glow's brightness
    float color[3];
    float branching;      // 0..1
    float duration;       // s: a flash's length (its strokes)
    int strokes;          // return strokes at most (1..6)
    float area;           // m: around the cells (or around distance/azimuth below without cells)
    float ldistance, lazimuth; // the area's center without storm cells
    float width;          // m: the channel's bright core
    float glow;           // the clouds' glow
    float flash_radius;   // m: the lit part of the cloud
    bool light_scene;     // lamps light the scene's objects
    float scene_light;    // W/m^2 at the origin at a stroke's peak (a sun's strength)
    int key_count;
    StormKey keys[STORM_MAX_KEYS];
} StormSettings;

void storm_settings_default(StormSettings* s);

// --- What the sky bakes and draws (resolved at a time; part of SkyParams) ---
typedef struct SkyStormCell {
    float x, y;           // m (the base's center)
    float radius, base, top;
} SkyStormCell;
typedef struct SkyStrike {
    float t0;             // s: the leader starts
    float x, y;           // m: where it hits the ground (cloud to ground) or the glow's center (inside the cloud)
    float z0, z1;         // m: the channel from z1 (in the cloud) down to z0 (0); inside the cloud: the glow's height
    float tx, ty;         // m: the channel's top's offset from (x, y)
    float intensity;
    int kind;
    uint32_t seed;
} SkyStrike;
typedef struct SkyStorm {
    int cell_count;
    SkyStormCell cell[STORM_MAX_CELLS];
    float shear_x, shear_y;  // m/s: the wind at the tops minus the ground's
    float move_x, move_y;    // unit: the cells' motion (the gust front ahead)
    float wind_x, wind_y;    // m/s: the ground's wind (the rain's slant)
    float darkness, definition, intensity;
    bool anvil, overshoot, shelf, mammatus, shafts;
    float anvil_size, anvil_thickness, shelf_size, shelf_height, mammatus_size, mammatus_depth;
    float shaft_density, shaft_width, virga;
    // the lightning (kernel only: not in the bake's key)
    int strike_count;
    SkyStrike strike[STORM_SKY_STRIKES];
    float l_rgb[3];       // the channel's radiance at a peak
    float l_glow, l_width, l_radius, l_branching, l_duration, l_frame_dt;
    int l_strokes;
} SkyStorm;

// The storm of a scene at a time (s), for the World's Sky node of wind wind_dir / wind_speed: the cells where they are
// then and the strikes whose flashes overlap [t0, t1].
void storm_resolve(const struct Scene* s, const StormSettings* st, float wind_dir, float wind_speed, float t, double t0, double t1,
                   SkyStorm* out);
// The wind (m/s, x y) at a height (m) and time, gusts included.
vec3 storm_wind(const StormSettings* st, float wind_dir, float wind_speed, float height, float t);

// --- Lightning ---
// The kernel's block for a resolved storm (kernel_sky_types.h LTB_*): writes up to cap floats, returns the count (0: no
// strike). haze: the haze distance (m).
int storm_kernel_block(const SkyStorm* st, float haze, float* out, int cap);
// A strike's flash at time t (the frame's mean over dt): the main channel's (every stroke), the first stroke's, and the
// leader's progress (0..1). The kernel's (kernel_storm.h) formula.
void storm_strike_flash_cpu(const SkyStorm* st, int strike, float t, float dt, float* main, float* first, float* progress);
// A strike's channel in 3D (m, from the origin): segments a -> b, their branch level (0: the main channel) and when
// the leader reaches them (0..1). Returns the count (<= STORM_SEGS).
typedef struct StormSegment { vec3 a, b; int level; float arrival; } StormSegment;
int storm_channel(const SkyStorm* st, int strike, StormSegment* seg, int cap);

// --- The scene ---
// The scene's storm lamps (STORM_LAMPS lights named STORM_LAMP_NAME.n): made when lightning lights the scene (main
// thread, outside the evaluation: they add objects), hidden when it does not.
void storm_ensure_lamps(struct Scene* s);
// Moves and dims them for a frame (anim_evaluate_scene calls it; any edit of the storm too, with the current frame).
void storm_update_lamps(struct Scene* s, float frame);
bool storm_is_lamp(const struct Scene* s, int object);

// The weather now, for the rain and other systems (the scene's current frame; false without a World sky).
typedef struct WeatherState {
    vec3 wind;            // m/s at the ground, gusts included (where it blows to)
    float wind_speed;     // |wind|
    float wind_dir;       // radians (0: towards +X)
    float gust;           // the gusts' factor now (1: the mean wind)
    float storm;          // 0..1: how stormy (0: no storm clouds)
    float rain;           // mm/h the storm suggests (0 without storm cells)
    float flash;          // 0..: the lightning's light at the origin now (1: a full stroke at scene_light)
    vec3 flash_dir;       // where it comes from (unit)
} WeatherState;
bool storm_weather(const struct Scene* s, WeatherState* out);

// --- Presets of the weather (sky.c applies them with the sky) ---
void storm_preset_clear(StormSettings* st); // no storm (the wind's gusts and shear kept at defaults)
void storm_preset_day(StormSettings* st);
void storm_preset_night(StormSettings* st);
void storm_preset_supercell(StormSettings* st); // a distant, isolated storm: anvil, mammatus, the clear sky around
void storm_preset_squall(StormSettings* st);    // a line of storms coming with a shelf cloud

// --- The .tlend lines (fileio.c): "storm <key> <value> ..." and one "skey ..." per key ---
void storm_write(FILE* f, const StormSettings* st);
bool storm_read_line(const char* line, StormSettings* st); // a "storm" or "skey" line
