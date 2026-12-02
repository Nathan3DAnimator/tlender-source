// Lighting (the Lighting workspace's data, no UI): the light settings Blender has and Tlender didn't (temperature,
// exposure, normalize, spread, shadows, portals), the lighters' tools of other programs (IES profiles, gobos, light
// groups and a light mixer, light and shadow linking, aim targets) and the units the Light Editor shows.
//
// Everything that changes the render goes through the shared kernel (kernel_light.h; render_light.c writes it), so the
// CPU and GPU renderers agree. Light groups are render channels: each one accumulates the light of its lights (and the
// World's, if it has one), so the image can be remixed afterwards without rendering again (lighting_mix_*).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"
#include "volumetrics.h"

struct Scene;
struct Object;

#define TL_MAX_LIGHT_GROUPS 16 // also the kernel's light channels (KMAX_LIGHT_CHANNELS)
#define TL_MAX_LIGHT_FILES 64  // IES profiles and gobo images of a scene
#define TL_LIGHT_NAME_LEN 64
#define TL_LIGHT_PATH_LEN 260

// Per object (Object.lx): a light's settings beyond the basic ones, and what any emitter (a light, a mesh with an
// emissive material) has: its light group and its linking.
typedef struct LightSettings {
    float exposure;         // stops: power x 2^exposure (Blender's light.exposure)
    float temperature;      // Kelvin (Blender's light.temperature), used with use_temperature
    bool use_temperature;   // color x the blackbody color of temperature (Rec.709, luminance 1)
    bool normalize;         // Blender's light.normalize: off = area lights emit P / pi per m^2, points P / (4 pi) per sr
                            // of their sphere seen face on (the size changes the brightness)
    bool cast_shadow;       // Blender's use_shadow: off = no shadow rays (passes through everything)
    bool portal;            // area light: a portal of the World (Cycles' is_portal): samples the sky through it
    float spread;           // area light: angle of its emission cone (Blender's spread, radians; pi = Lambertian)
    int group;              // light group + 1 (Scene.lighting.groups), 0: none (Blender's object.lightgroup)
    // Light linking (Cycles 4.0+): a collection + 1 (Scene.colls), 0: everything. Receivers: the objects it lights;
    // blockers: the objects that cast its shadows. _exclude: the collection's objects are the ones left out.
    int receivers, blockers;
    bool receivers_exclude, blockers_exclude;
    // IES profile (a file of Scene.lighting.files + 1, 0: none): the light's intensity per direction, Cycles' IES
    // Texture into the light's strength. Normalized: the brightest direction gets the plain intensity.
    int ies;
    bool ies_normalize;
    // Gobo / cookie: an image of Scene.lighting.files + 1 (0: none) that masks and tints the light: a spot projects it
    // over its cone, an area light shows it over its surface, a sun casts it in world space (scale: the image's size in
    // meters), a point light wraps it around itself (longitude and latitude).
    int gobo;
    float gobo_scale;       // spots and areas: 1 = the image covers the cone / the surface
    float gobo_rotation;    // radians, around the light's axis
    bool solo;              // the Light Editor's solo: with any light soloed only those render (the live mix: instantly)
    // Aim target (Look At, orbit, Place Highlight): where the light points, kept while it moves
    bool has_target;
    vec3 target;
    LightVolumetric vol;    // volumetric light (volumetrics.h): what it sends into the fog, its own light volume (R2, .tlend v84)
} LightSettings;

void light_settings_defaults(LightSettings* lx);

// A light group (Blender's view layer lightgroups), a channel of the render the Light Mixer remixes.
typedef struct LightGroup {
    char name[TL_LIGHT_NAME_LEN];
    float exposure;  // mixer gain in stops
    float tint[3];   // mixer color
    bool mute, solo;
} LightGroup;

typedef enum LightFileKind { LIGHT_FILE_IES = 0, LIGHT_FILE_GOBO = 1 } LightFileKind;
typedef struct LightFile {
    char path[TL_LIGHT_PATH_LEN]; // a file, or a generated gobo ("gobo:<pattern>:...", lighting_gobo_key)
    uint8_t kind;                  // LightFileKind
} LightFile;

// What the render's light channels hold (Render Properties > Light Mixer).
typedef enum LightMixMode {
    LMIX_OFF = 0,  // one image
    LMIX_GROUPS,   // a channel per light group (Blender's light groups)
    LMIX_LIGHTS,   // a channel per light (up to TL_MAX_LIGHT_GROUPS): each light remixes on its own
} LightMixMode;

// Scene.lighting
typedef struct SceneLighting {
    LightGroup groups[TL_MAX_LIGHT_GROUPS];
    int group_count;
    int world_group;        // the World's light group + 1, 0: none (Blender's world.lightgroup)
    LightFile files[TL_MAX_LIGHT_FILES];
    int file_count;
    int mix_mode;           // LightMixMode of the final render
    bool live_viewport;     // Rendered viewports render a channel per light: the Light Editor's power, color,
                            // exposure, temperature and on/off remix the image at once instead of rendering again
    int unit;               // LightUnit the Light Editor shows
    uint32_t revision;      // bumped by the mixer and the Light Editor (the views re-mix)
} SceneLighting;

void scene_lighting_defaults(SceneLighting* L);
int lighting_group_add(SceneLighting* L, const char* name);     // index, -1 when full; the name is made unique
void lighting_group_remove(struct Scene* s, int group);         // the emitters of the group get none
int lighting_group_find(const SceneLighting* L, const char* name); // -1
int lighting_file_add(SceneLighting* L, const char* path, int kind); // reuses an equal entry; index, -1 when full
const char* lighting_file_path(const struct Scene* s, int file_plus_one); // NULL for 0 / out of range

// --- Colors and units ----------------------------------------------------------------------------------------------
// Cycles' blackbody (Rec.709, luminance 1), Blender's light.temperature_color: 800..12000 K (clamped).
void lighting_blackbody(float kelvin, float rgb[3]);
// The color a light emits: its color x the temperature's (when on).
void lighting_light_color(const struct Object* o, float rgb[3]);
// Its power after the exposure (W; the sun's W/m^2).
float lighting_light_power(const struct Object* o);

// The Light Editor's units of the intensity: Blender's watts, or photometric values with Blender's glTF conventions
// (683 lm/W): lumens (the flux of point, spot and area lights), candela (their intensity; spots as points),
// lux (the sun) and nits (an area's luminance); EV is log2 of the photometric value (EV100 for lux: lux / 2.5).
typedef enum LightUnit { LUNIT_WATT = 0, LUNIT_LUMEN, LUNIT_CANDELA, LUNIT_EV, LUNIT_COUNT } LightUnit;
const char* lighting_unit_name(int unit, int light_type); // msgid ("W", "lm", "cd", "lux", "nit", "EV")
// Watts (the sun's W/m^2) <-> the unit, for a light of this type and surface area (m^2, area lights).
double lighting_watts_to_unit(double watts, int unit, int light_type, double area);
double lighting_unit_to_watts(double value, int unit, int light_type, double area);
float lighting_light_area(const struct Object* o); // area lights: the emitting surface (m^2, object scale included)

// --- IES profiles (IESNA LM-63, the formats Cycles reads) -----------------------------------------------------------
// Cycles' processed form: horizontal angles 0..2 pi (type C mirrored to the full circle), vertical angles 0..pi from
// the light's -Z, intensities in W/sr per candela x Cycles' 4 pi / 177.83 conversion (its IES Texture output).
typedef struct IesProfile {
    int h_count, v_count;
    float* h;     // radians
    float* v;     // radians
    float* value; // h_count x v_count (one row per horizontal angle)
    float peak;   // the brightest value
} IesProfile;
bool ies_parse(const char* text, size_t len, IesProfile* out, char* err, size_t err_cap);
bool ies_load(const char* path, IesProfile* out, char* err, size_t err_cap);
void ies_free(IesProfile* p);
// Cycles' kernel_ies_interp (bicubic over the angles) at the direction d in the light's frame (unit, -Z = 0 degrees).
float ies_eval(const IesProfile* p, vec3 d);
// The kernel's table of a profile: [h_count, v_count, h..., v..., values...] (ints bit-cast), floats written.
int ies_table_size(const IesProfile* p);
void ies_table_write(const IesProfile* p, float* out, float scale);
// Cached by path (the kernel builds read profiles once): NULL when missing or invalid. lighting_ies_reload drops it.
const IesProfile* lighting_ies_get(const char* path);
void lighting_ies_reload(const char* path);

// --- Gobos ---------------------------------------------------------------------------------------------------------
// Generated patterns (no file): an image key the image cache makes on demand (image_set_key_provider):
// "gobo:<pattern>:<count>:<softness>", 256 x 256, white where the light passes.
typedef enum GoboPattern {
    GOBO_WINDOW = 0, // a window: panes between bars
    GOBO_BLINDS,     // venetian blinds: slats
    GOBO_LEAVES,     // dappled light through leaves
    GOBO_DOTS,       // a grid of round holes
    GOBO_RING,       // a ring (a ring light from a disk)
    GOBO_SOFTBOX,    // a softbox face: bright center, darker edge and a grid
    GOBO_STRIPES,    // stripes (a strip box, a projector's lines)
    GOBO_PATTERN_COUNT
} GoboPattern;
const char* lighting_gobo_pattern_name(int pattern); // msgid
void lighting_gobo_key(char* out, size_t cap, int pattern, int count, float softness);
bool lighting_gobo_is_key(const char* path);
// RGBA8 pixels (alpha 255) of a gobo key, top row first (the image cache's order); false when the key is not a gobo.
bool lighting_gobo_pixels(const char* key, int* w, int* h, uint8_t** rgba);
void lighting_gobo_register(void); // installs the image key provider (once)

// --- Light and shadow linking ---------------------------------------------------------------------------------------
// The kernel's light sets (Cycles' light_set_membership): objects with the same emitters reaching them share a set;
// each emitter keeps a bit mask of the sets it lights (and of the sets that shadow it). Up to 32 sets; without any
// linking every object is in set 0 and every mask is all ones.
#define TL_LIGHT_SETS 32
typedef struct LightLinkSets {
    int* light_set;          // per object: its receiver set
    int* shadow_set;         // per object: its blocker set
    uint32_t* light_mask;    // per object (emitters): the receiver sets it lights
    uint32_t* shadow_mask;   // per object (emitters): the blocker sets that cast its shadows
    int nlight_sets, nshadow_sets;
    bool any_light, any_shadow; // some emitter links (the kernel's KD_FLAG_LINKING / KD_FLAG_SHADOW_LINKING)
    bool overflow;           // more than TL_LIGHT_SETS combinations: the extra ones share the last set
} LightLinkSets;
bool lighting_link_sets(const struct Scene* s, LightLinkSets* out);
void lighting_link_sets_free(LightLinkSets* l);
// Does emitter e light object o (receiver linking) / does object o shadow emitter e (blocker linking)?
bool lighting_links(const struct Scene* s, int emitter, int object);
bool lighting_blocks(const struct Scene* s, int emitter, int object);

// --- Light channels and the mixer ------------------------------------------------------------------------------------
// What each channel of a render holds, made when the render's scene is built (render_light.c) and kept with the job.
typedef struct LightAovMap {
    int mode;                         // LightMixMode actually used (LMIX_OFF: no channels)
    int count;                        // channels
    int object[TL_MAX_LIGHT_GROUPS];  // LMIX_LIGHTS: the light of each channel
    int group[TL_MAX_LIGHT_GROUPS];   // LMIX_GROUPS: the group of each channel
    float ref[TL_MAX_LIGHT_GROUPS][3]; // LMIX_LIGHTS: what the channel was rendered with (power x color)
} LightAovMap;
// The channels a render of the scene gets: `live` asks for one per light (the Rendered viewport's live mix), else the
// scene's mix mode. Lights past the last channel render into the image as usual.
void lighting_aov_plan(const struct Scene* s, bool live, LightAovMap* out);
// Per channel the color factor of the current settings (mixer gains, mute, solo; LMIX_LIGHTS: the lights' power,
// color, exposure, temperature, on/off against what was rendered) and the factor of the rest (0 when soloing).
void lighting_mix_factors(const struct Scene* s, const LightAovMap* map, float k[][3], float* rest);
// image = rest x (combined - sum of channels) + sum of k x channel, in place over `combined` (float3 per pixel);
// channels: count x pixels x 3 floats (the means).
void lighting_mix_apply(float* combined, const float* channels, size_t pixels, int count, const float k[][3], float rest);
// True when the factors are all 1 and rest 1 (the image is the combined one).
bool lighting_mix_is_identity(int count, const float k[][3], float rest);
// Bakes the current mix into the lights (Light Mixer > Apply): group gains become the lights' power and
// color, groups reset.
void lighting_mix_bake(struct Scene* s);
// What a render of the scene depends on among the lighting settings and the lights' own ones (folded into h): with `live`
// the channel lights' power, color, exposure, temperature, on / off and solo stay out (the mix applies them), as do
// the mixer's group gains. The Rendered viewport hashes the rest of the scene itself.
uint64_t lighting_render_hash(const struct Scene* s, bool live, uint64_t h);

// --- Placement and aiming (Blender's Track To, Gaffer's and Light Wrangler's highlight placement) --------------------
// Rotation (Euler XYZ) that points an object's -Z from `from` at `to`, its X kept level (world up +Z; straight down
// or up: X along world X).
vec3 lighting_look_rotation(vec3 from, vec3 to);
// Where a light goes for its highlight (reflection) to land on the surface point P of normal N seen from `eye`, at
// `dist` from P: along the view ray reflected about N. Diffuse placement (reflect = false): along N.
vec3 lighting_place_position(vec3 eye, vec3 P, vec3 N, float dist, bool reflect);
// Orbit the light around its target by yaw / pitch (radians, around world Z and the light's horizontal axis), keeping
// the distance; the pitch stays within (-89, 89) degrees of the horizon.
vec3 lighting_orbit(vec3 pos, vec3 target, float yaw, float pitch);
// Points light object o at its target (or at `to` when given), setting its rotation (no parent: world).
void lighting_aim(struct Scene* s, int object, const vec3* to);

// --- Presets and rigs --------------------------------------------------------------------------------------------------
typedef enum LightPreset {
    LPRESET_SOFTBOX = 0, // a square area light with a 60 degree spread grid
    LPRESET_STRIPBOX,    // a long thin area light (rims and edges)
    LPRESET_OCTABOX,     // a big disk with a soft spread
    LPRESET_RING,        // a disk with a ring gobo (beauty / ring light)
    LPRESET_SPOT_FRESNEL,// a hard-edged spot with a small radius
    LPRESET_WINDOW,      // an area light with a window gobo (sunlight through a window)
    LPRESET_PRACTICAL,   // a warm small point light (2700 K) for lamps in the scene
    LPRESET_SUN_GOLDEN,  // a low warm sun (golden hour)
    LPRESET_SUN_NOON,    // a high sun
    LPRESET_SKY_PORTAL,  // a World portal (put it in a window)
    LPRESET_GOD_RAYS,    // S31, divine light: a warm spot through leaves with its own light volume (visible shafts)
    LPRESET_COUNT
} LightPreset;
const char* lighting_preset_name(int preset); // msgid
// Adds a light of the preset at `at` (aimed at `target` when non-NULL); the object index, -1 on failure.
int lighting_add_preset(struct Scene* s, int preset, vec3 at, const vec3* target);

typedef enum LightRig {
    LRIG_THREE_POINT = 0, // key, fill and rim (back) light
    LRIG_REMBRANDT,       // a high side key (45 / 45 degrees) and a dim fill: the triangle under the eye
    LRIG_BUTTERFLY,       // a key high in front (paramount) and a fill from below
    LRIG_SPLIT,           // a key at 90 degrees: half the face lit
    LRIG_LOOP,            // a key 30-45 degrees off the camera, a little higher than the eyes
    LRIG_PRODUCT,         // two strip boxes at the sides, a top softbox and a back light: a product on a table
    LRIG_PORTRAIT,        // a big octa key, a reflector-like fill, a hair light and a background light
    LRIG_OUTDOOR,         // sun and a sky portal-free fill from the sky side
    LRIG_COUNT
} LightRig;
const char* lighting_rig_name(int rig); // msgid
const char* lighting_rig_description(int rig); // msgid
// Adds a rig around the bounds center c (radius r, the subject's size) seen from `view_dir` (unit, from the subject
// towards the viewer/camera, horizontal part used): the lights go into a new collection "<rig>" and get a light
// group each (key, fill, rim...). Returns the lights added (indices in out, up to cap).
int lighting_add_rig(struct Scene* s, int rig, vec3 c, float r, vec3 view_dir, int* out, int cap);

// Files (.tlend v56): the settings as "name=value;..." (Blender's names where it has them), read back over the defaults.
void light_settings_params(const LightSettings* lx, char* out, size_t cap);
void light_settings_set_params(LightSettings* lx, const char* list);
bool light_settings_is_default(const LightSettings* lx);

// Renamed / removed collections and objects (the receivers, blockers): collection.c and scene.c call these.
void lighting_colls_removed(struct Scene* s, const int* remap, int old_count);
