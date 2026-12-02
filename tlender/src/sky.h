// Physical sky (sky.c, sky_clouds.c; the kernel side in kernel/kernel_sky.h): Blender's Sky Texture (Single / Multiple
// Scattering, the Nishita model and Hillaire's multiple scattering) and Tlender's Sky node, which adds the time of day,
// the moon with its phase, the stars, a night glow and a layer of volumetric clouds.
//
// How it renders: the atmosphere (and the clouds, when on) is baked on the CPU into an equirectangular image of the
// upper hemisphere (the image cache's "sky:" keys, float, served by sky_image_provider), which the kernel instruction
// NODE_TEX_SKY reads; the sun and moon discs and the stars are drawn by the kernel analytically (sharp at any zoom),
// behind the clouds' transmittance (a second image). A bake is keyed by everything it depends on (the parameters, the
// sun and moon directions, the clouds' time), so a static sky is baked once and animated clouds once per frame.
// The same instruction runs in the three engines (the World's node program), the World's importance map and the
// Material Preview's fit of the World (they evaluate the World's program).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "storm.h"

struct Scene;
struct Node;
struct NodeTree;

// Blender's sky_type values (NodeTexSky.sky_model in DNA, Blender 5.x): 0 Preetham, 1 Hosek-Wilkie, 2 Single
// Scattering (Nishita), 3 Multiple Scattering. The node's menu lists them in the RNA order (Single, Multiple, Preetham,
// Hosek); Preetham and Hosek-Wilkie render as Multiple Scattering (approximated).
#define SKY_DNA_PREETHAM 0
#define SKY_DNA_HOSEK 1
#define SKY_DNA_SINGLE 2
#define SKY_DNA_MULTIPLE 3

typedef enum SkyModel { SKY_MODEL_SINGLE = 0, SKY_MODEL_MULTIPLE = 1 } SkyModel;
typedef enum SkySunMode { SKY_SUN_MANUAL = 0, SKY_SUN_TIME = 1, SKY_SUN_OBJECT = 2 } SkySunMode;
typedef enum SkyCloudQuality { SKY_CLOUDS_LOW = 0, SKY_CLOUDS_MEDIUM = 1, SKY_CLOUDS_HIGH = 2, SKY_CLOUDS_ULTRA = 3 } SkyCloudQuality;

// Everything a sky depends on, resolved (the sun's direction already known).
typedef struct SkyParams {
    int model;           // SkyModel
    float sun_elevation; // radians above the horizon
    float sun_rotation;  // radians (Blender's: 0 puts the sun at +Y, growing counterclockwise seen from above)
    bool sun_disc;
    float sun_size;      // angular diameter (radians)
    float sun_intensity; // multiplier of the disc
    bool sun_disc_camera_only; // a sun lamp lights the scene (the disc is only seen by camera rays: no double sun)
    float altitude;      // m (1..59999)
    float air, aerosol, ozone; // density multipliers
    float ground_albedo; // multiple scattering's ground bounce
    // Tlender's extensions (all off in Blender's Sky Texture)
    bool moon;
    float moon_elevation, moon_rotation; // like the sun's
    float moon_size;     // angular diameter (radians)
    float moon_intensity;
    float stars;         // star brightness (0: none)
    float star_density;  // 0..1
    float star_rotation[9]; // the sky's rotation (sidereal): directions are multiplied by it before the stars' grid
    float night;         // night brightness (airglow, the moonlit sky and the stars are scaled by it)
    bool clouds;
    float cloud_coverage, cloud_density, cloud_bottom, cloud_thickness, cloud_scale, cloud_detail;
    float cloud_wind_dir, cloud_wind_speed; // radians (0: towards +X), m/s
    float cloud_albedo;  // 0..1: the clouds' single scattering albedo (storm clouds are darker)
    float cloud_time;    // s: where the wind moved the clouds to
    bool cloud_warp;     // the kernel moves the baked clouds with the wind from cloud_time to the scene's time (the viewport)
    int cloud_quality;   // SkyCloudQuality
    // The World's weather (storm.h, wave 0.11): the wind's shear (the layer's shapes move with the wind at their
    // height), the storm cells where they are at cloud_time and the strikes of lightning the kernel draws (not baked)
    float wind_shear, wind_veer;
    SkyStorm storm;
} SkyParams;

// Blender's defaults (the Sky Texture node), then Tlender's for the rest (no moon, stars or clouds).
void sky_params_default(SkyParams* p);

// The sun's direction from Blender's elevation / rotation (geographical_to_direction(elevation, rotation + pi / 2)).
vec3 sky_dir_from_angles(float elevation, float rotation);
void sky_angles_from_dir(vec3 d, float* elevation, float* rotation);
// The sun's position at a time of day (hours, solar time), day of the year (1..365) and latitude (radians, + north):
// elevation and Blender rotation, with north along +Y turned by north_offset. The moon of that phase (0 new, 0.5 full)
// is the sun's position phase * 24 hours later (same declination: a simple, plausible sky).
void sky_sun_position(float hours, float day, float latitude, float north_offset, float* elevation, float* rotation);
// The sky's rotation (sidereal) at that time: the celestial pole tilted by the latitude, a turn per day.
void sky_star_rotation(float hours, float latitude, float north_offset, float m[9]);

// --- The node's data ---
// NODE_TEX_SKY (Blender's Sky Texture) and NODE_SKY (Tlender's Sky) to SkyParams, with the scene of the sky context
// (time of day speed, clouds' time, the sun object; see sky_context_set). False for another node type.
bool sky_params_from_node(const struct Node* n, SkyParams* p);
// Inputs of Tlender's Sky node (TlShaderNodeSky): the indices in Node.in
enum {
    SKYIN_VECTOR = 0,
    SKYIN_SUN_ELEVATION, SKYIN_SUN_ROTATION, SKYIN_HOURS, SKYIN_DAY, SKYIN_LATITUDE, SKYIN_NORTH, SKYIN_TIME_SPEED,
    SKYIN_SUN_DISC, SKYIN_SUN_SIZE, SKYIN_SUN_INTENSITY,
    SKYIN_ALTITUDE, SKYIN_AIR, SKYIN_AEROSOL, SKYIN_OZONE,
    SKYIN_MOON, SKYIN_MOON_PHASE, SKYIN_MOON_SIZE, SKYIN_MOON_INTENSITY, SKYIN_STARS, SKYIN_STAR_DENSITY, SKYIN_NIGHT,
    SKYIN_CLOUDS, SKYIN_COVERAGE, SKYIN_CLOUD_DENSITY, SKYIN_CLOUD_ALTITUDE, SKYIN_CLOUD_THICKNESS, SKYIN_CLOUD_SCALE,
    SKYIN_CLOUD_DETAIL, SKYIN_WIND_DIR, SKYIN_WIND_SPEED, SKYIN_CLOUD_ALBEDO,
    SKYIN_COUNT
};
// Props of the Sky node: 0 scattering (SkyModel), 1 sun position (SkySunMode), 2 clouds quality (SkyCloudQuality).
// The sun object's name lives in Node.image (sun mode Object).
// Inputs of Blender's Sky Texture (ShaderNodeTexSky): its node properties as settings
enum {
    TSKY_VECTOR = 0, TSKY_SUN_DISC, TSKY_SUN_SIZE, TSKY_SUN_INTENSITY, TSKY_SUN_ELEVATION, TSKY_SUN_ROTATION,
    TSKY_ALTITUDE, TSKY_AIR, TSKY_AEROSOL, TSKY_OZONE, TSKY_TURBIDITY, TSKY_GROUND_ALBEDO, TSKY_COUNT
};
// prop[0]: the type in the menu order (0 Single, 1 Multiple, 2 Preetham, 3 Hosek-Wilkie)
int sky_menu_from_dna(int dna);
int sky_dna_from_menu(int menu);

// --- The clouds' time ---
// Exact (the default: the final renders, the tests): the clouds are baked at the frame's time, a bake per frame when
// the wind moves them. View (the app's viewports, Tempo real): baked at the start of its SKY_TIME_BUCKET seconds and moved
// by the kernel with the wind to the scene's time (KD_SCENE_TIME): playing the timeline neither bakes nor converts the
// scene again (until the next bucket). Still: the bucket without the motion (Material Preview's map of the World).
enum { SKY_TIME_EXACT = 0, SKY_TIME_VIEW = 1, SKY_TIME_STILL = 2 };
#define SKY_TIME_BUCKET 20.0f
void sky_set_time_mode(int mode);
int sky_time_mode(void);
// In the view mode, the World has clouds the wind moves: the viewports follow the scene's time (KD_SCENE_TIME) every frame.
bool sky_scene_moving(const struct Scene* s);
// Once a frame in the viewports: moving clouds near the end of their bucket get the next one baked on a thread.
void sky_view_tick(const struct Scene* s);

// --- The sky context (thread-local): the scene the compiler resolves the sun object and the clouds' time with ---
void sky_context_set(const struct Scene* s);
void sky_context_clear(void);
// A hash of what the World's skies bake from (their resolved parameters): the viewport and the real-time engine add it
// to the World's part of their hashes, so a moving sun object or animated clouds re-render. 0 without a sky.
uint64_t sky_scene_key(const struct Scene* s);
// The light of a sun lamp an Object-mode sky follows (or the moon's): its color tinted by the atmosphere's
// transmittance at its elevation (normalized to the zenith's), 0 below the horizon. False when no sky follows it.
bool sky_lamp_tint(const struct Scene* s, int object, float rgb[3]);

// --- Compiling (svm_sky_nodes.inc) ---
// What the instruction needs besides the images: the floats after its operands (SKYD_* in kernel/kernel_sky.h) and its
// flags (SKYF_*). keys: the radiance image's key and the clouds' transmittance image's key ("" without clouds).
typedef struct SkyInstr {
    int flags;
    float data[40];
    char key_sky[64], key_clouds[64];
    int width; // the radiance image's width (the World's importance map Auto resolution)
    int lightning_n;     // floats of the lightning's block (kernel_storm.h), 0: none
    float lightning[4 + STORM_SKY_STRIKES * (40 + 48 * 5)];
} SkyInstr;
void sky_instr_make(const SkyParams* p, SkyInstr* out);

// --- Baking ---
typedef struct SkyBake {
    int width, height;   // upper hemisphere: row 0 at the horizon, row height - 1 at the zenith (v = sqrt(elevation / (pi/2)))
    float* radiance;     // RGB per texel (the atmosphere, the moonlit sky and the clouds)
    float* cloud_trans;  // transmittance of the clouds per texel (NULL without clouds)
    double seconds;      // time the bake took
} SkyBake;
// Bakes a sky (any thread; parallel inside). The caller frees with sky_bake_free.
bool sky_bake(const SkyParams* p, SkyBake* out);
void sky_bake_free(SkyBake* b);
// The atmosphere seen along d (linear Rec.709, the units of Blender's Sky Texture), without the sun's disc and the
// clouds: what the baked image holds where there are no clouds. For tests.
vec3 sky_atmosphere_radiance(const SkyParams* p, vec3 d);
// Blender's sun disc radiance at the disc's center (linear Rec.709, times the intensity).
vec3 sky_sun_radiance(const SkyParams* p);
// The atmosphere's transmittance towards the sun from the ground (RGB).
vec3 sky_sun_transmittance(const SkyParams* p, float elevation);

// The image provider of the "sky:" keys (installed by sky_install): float RGBA, top row first.
void sky_install(void);
// Statistics of the last bake (the Sky node's panel).
typedef struct SkyStats {
    int bakes;
    int prefetched; // of them, baked ahead on a thread (the next time bucket of moving clouds: sky_view_tick)
    double last_seconds;
    int last_width, last_height;
    bool last_clouds;
} SkyStats;
SkyStats sky_stats(void);

// --- Clouds (sky_clouds.c) ---
// Raymarches the cloud layer along d from the sky's camera: inscattered radiance (rgb) and transmittance (a). The
// atmosphere's light (sun, moon, ambient) comes from the SkyLight prepared once per bake.
typedef struct SkyLight {
    vec3 sun_dir, moon_dir;
    vec3 sun_rgb, moon_rgb;    // irradiance of the sun and the moon at the clouds (after the atmosphere)
    vec3 ambient_top, ambient_bottom; // isotropic sky light above the clouds and ground light below
    vec3 haze_rgb;             // the far atmosphere's color the distant clouds fade into
    float haze_distance;       // m
} SkyLight;
void sky_clouds_init(void); // the noise textures (once; thread-safe)
vec3 sky_cloud_march(const SkyParams* p, const SkyLight* l, vec3 d, float jitter, float* trans);
float sky_cloud_density(const SkyParams* p, vec3 pos_m, int lod); // pos relative to the camera, m (tests)
// The share of the light that gets through the cloud layer on average (the clear part, and a thick slab's diffuse
// transmission where it is covered): what lights the ground and the haze below an overcast sky.
float sky_cloud_deck_transmittance(const SkyParams* p);

// --- Presets (Blender-like World trees: Tlender's Sky -> Background -> World Output) ---
typedef enum SkyPreset {
    SKY_PRESET_SUNRISE, SKY_PRESET_MORNING, SKY_PRESET_NOON, SKY_PRESET_AFTERNOON, SKY_PRESET_SUNSET, SKY_PRESET_DUSK,
    SKY_PRESET_NIGHT, SKY_PRESET_FULL_MOON, SKY_PRESET_CLOUDY, SKY_PRESET_OVERCAST, SKY_PRESET_STORM, SKY_PRESET_RAIN,
    SKY_PRESET_DAY_CYCLE,
    // wave 0.11: the weather (storm.h; the storm presets also turn the rain on, except the distant supercell)
    SKY_PRESET_CLEAR, SKY_PRESET_STORM_DAY, SKY_PRESET_STORM_NIGHT, SKY_PRESET_STORM_SUNSET, SKY_PRESET_SUPERCELL,
    SKY_PRESET_SQUALL, SKY_PRESET_COUNT
} SkyPreset;
// The presets' group in the World's panel: 0 the time of day, 1 the weather.
int sky_preset_group(int preset);
const char* sky_preset_name(int preset); // msgid
const char* sky_preset_tip(int preset);  // msgid
// Puts the preset's tree in the World (made when missing) and, for the presets that need it, the render exposure. A
// day cycle sets the time speed so the playback goes through a day; a sun lamp named sun_object (when not NULL)
// follows the sky. False without memory.
bool sky_preset_apply(struct Scene* s, int preset);
// The Sky node of the World's tree (the first one), -1 if none.
int sky_world_node(const struct NodeTree* t);
// The width of the image a sky node bakes (the World's importance map Auto resolution); 0 for other nodes.
int sky_node_width(const struct Node* n);
