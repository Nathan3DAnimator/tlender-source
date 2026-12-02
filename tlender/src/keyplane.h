// The key's image plane (Key inteligente A4): the footage cut out by a mask's matte (roto_matte.h), on a plane in front
// of the tracking camera, filling its frame, so the 3D scene meets the filmed person: the lights shine on it, it casts
// and takes shadows, it shows in reflections, and the 3D objects pass in front of or behind it by their distance.
// No UI here (also in the tests).
//
// The plane is a mesh object (a 2 x 2 plane, its UVs the image) parented to the camera without inverse: keyplane_fit
// puts it `distance` meters in front of the lens, scaled to the camera's frame there (the lens, the sensor, the shift
// and the render's aspect, as the renderer's camera rays: camera_view_params), so each pixel of the footage falls on
// the pixel that filmed it. Its material reads the image "keyplane:<object>" (an Image Texture), which this module
// serves frame by frame (keyplane_update_frames, from imagelib_update_frames): the mask's clip at the scene frame,
// undistorted to the scene camera's pinhole when the clip is a solved movie clip (as the camera background with
// REF_UNDISTORT), its alpha the mask (the matte layer, or every layer) plus the areas.
//
// Areas: closed curve objects in the world (the floor of the tracking, a table...) tied to a plane
// (Object.keyplane_area): projected by the camera at each frame and rasterized by mask_raster with exact coverage,
// their value is added to the plane's alpha (the max), so the floor of the footage shows too. They do not render
// themselves (hide_render). keyplane_add_area makes one on the floor (z = 0, the tracking's Set Floor) where the
// camera sees it; keyplane_area_snap_floor puts its points back on the floor after an edit.
//
// Shading (KeyPlane.shading):
// - Lit: a Principled BSDF with the footage as its color and alpha: the 3D lights light it (the footage's own light
//   then counts twice), shadows fall on it naturally.
// - Footage colors ("sem sombreamento"): the footage as emission seen by the camera and in reflections (its own
//   colors), a diffuse surface of it for the bounced light; its emission is no light (Material Output's Emission:
//   OUTPUT_EMIT_SEEN), and with receive_shadow the lights' shadows darken it (OUTPUT_EMIT_SEEN_SHADOWED: the kernel
//   multiplies it by the visibility of a picked light, KMAT_FLAG_EMIT_SHADOWED).
// - Lit by the scene with the PBR maps (A5, key_pbr.h): the maps baked per frame into a folder (keyplane_pbr_bake:
//   albedo, normal, roughness, metallic of the plane's own image) drive a Principled BSDF (the albedo its color, the
//   normal through a tangent-space Normal Map, roughness and metallic), the footage's matte its alpha: the 3D lights
//   light the person as an object (relit, not the footage's light twice). The frame's maps are the nearest baked frame
//   at or before it (else the first one): baking every Nth frame gives the in-between ones the last key's.
// cast_shadow off: shadow rays pass it (Light Path's Is Shadow Ray into a Transparent BSDF).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"

#define KEYPLANE_PREFIX "keyplane:"
#define KEYPLANE_MASK_LEN 64 // MASK_NAME_LEN
#define KEYPLANE_PBR_LEN 260 // TL_IMAGE_PATH_LEN

typedef enum KeyPlaneShading { KP_SHADE_LIT = 0, KP_SHADE_FOOTAGE = 1, KP_SHADE_PBR = 2, KP_SHADE_COUNT } KeyPlaneShading;

// The keys of the PBR maps' images: "keyplane:<object>|albedo", "|normal", "|material" (R roughness, G metallic).
enum { KP_PBR_ALBEDO = 0, KP_PBR_NORMAL = 1, KP_PBR_MATERIAL = 2, KP_PBR_KEYS };

// What makes a mesh object a key plane (Object.keyplane; .tlend v104 "okeyplane").
typedef struct KeyPlane {
    bool on;
    uint8_t shading;      // KeyPlaneShading
    bool cast_shadow;     // shadow rays stop at it (where its alpha is)
    bool receive_shadow;  // footage colors: the lights' shadows darken it (lit: always)
    float distance;       // meters in front of the camera (along its view axis)
    char mask[KEYPLANE_MASK_LEN]; // the mask: its clip is the footage, its value the alpha ("" none: only the areas)
    int layer;            // the mask's layer (-1: the whole mask, every layer)
    // A5 (.tlend v105 "okpbr"): the folder of the baked PBR maps (f<frame>_albedo.png ...; "" none) and the Normal
    // Map's strength of the PBR shading
    char pbr_dir[KEYPLANE_PBR_LEN];
    float pbr_normal;
} KeyPlane;

struct Scene;
struct Object;
struct Mask;

void keyplane_default(KeyPlane* k); // off, lit, casts and takes shadows, 3 m, the whole mask
const char* keyplane_shading_name(int shading); // msgid
// The image key of a plane object's frames ("keyplane:<name>").
void keyplane_key(const char* object_name, char* out, size_t cap);
bool object_is_keyplane(const struct Object* o);
// The plane's camera (its parent, a camera), -1 without one.
int keyplane_camera(const struct Scene* s, int plane);
// The plane's mask (KeyPlane.mask), NULL without one.
const struct Mask* keyplane_mask(const struct Scene* s, const struct Object* plane);
// The size of the plane's image: its mask's clip (else the render's resolution).
void keyplane_image_size(const struct Scene* s, const struct Object* plane, int* w, int* h);

// Puts the plane at its distance in front of its camera and scales it to the camera's frame there (its local
// transform under the camera). False without a camera. True also when nothing changed.
bool keyplane_fit(struct Scene* s, int plane);
// The world corners of the plane's image (u, v) = (0, 0), (1, 0), (1, 1), (0, 1) for a camera world matrix (the tests:
// the alignment).
void keyplane_corners(const struct Scene* s, const struct Object* plane, mat4 cam_world, vec3 out[4]);
// (Re)builds the plane's material from its settings (made when the plane has none of its own): the Image Texture of
// its key, the shading, the shadows. Returns the material index, -1 when full.
int keyplane_build_material(struct Scene* s, int plane);

// --- Projection ---
// Where the plane's camera puts a world point at a camera world matrix: the normalized image coordinates (0..1, y
// up) and the depth along the view (> 0 in front). w x h: the image (its aspect against the render's).
typedef struct KeyPlaneProj {
    mat4 view;          // world -> camera (inverse of its world matrix)
    float half_w, half_h, off_x, off_y; // camera_view_params of the render
    float near_z;       // the clipping distance used for the areas (the camera's clip start, at least 1 mm)
} KeyPlaneProj;
bool keyplane_projection(const struct Scene* s, int camera, mat4 cam_world, KeyPlaneProj* out);
bool keyplane_project(const KeyPlaneProj* p, vec3 world, float* nx, float* ny, float* depth);

// --- Areas ---
// The plane an area curve adds to: its index, -1 when the object is no area (or the plane is gone).
int keyplane_area_owner(const struct Scene* s, const struct Object* area);
// The areas' coverage at a camera world matrix: w * h floats, row 0 at the bottom, 0..1 (the max over every area of
// the plane; closed splines only, clipped at the camera's near plane). False without memory; all zero without areas.
bool keyplane_areas_raster(const struct Scene* s, int plane, const KeyPlaneProj* p, float frame, int w, int h, float* out);
// A new area: a closed rectangle (poly spline) on the floor (z = 0) where the camera looks at the current frame,
// tied to the plane, out of the render. Returns the curve object's index, -1 with err.
int keyplane_add_area(struct Scene* s, int plane, char* err, size_t err_cap);
// The area's points onto the floor (world z = 0, through its object's transform). Returns how many moved.
int keyplane_area_snap_floor(struct Scene* s, int area);

// --- Frames ---
// The plane's image at a scene frame for a camera world matrix: RGBA16 straight alpha, top row first (malloc'd), w x h
// = keyplane_image_size. The footage undistorted (a solved clip's lens), the alpha max(mask, areas). False with err.
bool keyplane_frame_rgba16(const struct Scene* s, int plane, int frame, mat4 cam_world, uint16_t** out, int* w, int* h,
                           char* err, size_t err_cap);
// The images of the planes that something shows, made for the scene frame when their inputs changed (the footage's
// frame, the mask, the areas, the camera); the first request of a key is served at the last frame given here.
// Called by imagelib_update_frames. True when an image changed.
bool keyplane_update_frames(const struct Scene* s, int frame, bool wait);
// Forgets the cached state (tests, a new scene).
void keyplane_reset(void);

// --- PBR maps (A5, key_pbr.h) ---
struct KeyPbrParams;
struct KeyPbrReport;
// The key of one of the plane's PBR images (KP_PBR_*).
void keyplane_pbr_key(const char* object_name, int which, char* out, size_t cap);
// The folder's file of a map (KPBR_MAP_*) at a frame: <dir>/f<frame, 5 digits>_<map>.png.
void keyplane_pbr_path(const char* dir, int frame, int map, char* out, size_t cap);
// The baked frame used at a scene frame: the nearest at or before it, else the first after; -1 when none.
int keyplane_pbr_frame(const char* dir, int frame);
// Bakes the plane's maps from frame f0 to f1 every `step` frames (the plane's image at each one: the footage, the
// matte, the areas) into its pbr_dir (made when ""), as 16-bit PNGs, and also EXRs when exr. progress (may be NULL)
// gets the frames done, false cancels. The last frame's report into rep (may be NULL). Returns the frames baked, -1
// with err.
typedef bool (*KeyPlaneBakeProgress)(void* user, int done, int total);
int keyplane_pbr_bake(struct Scene* s, int plane, int f0, int f1, int step, const struct KeyPbrParams* p, bool exr,
                      KeyPlaneBakeProgress progress, void* user, struct KeyPbrReport* rep, char* err, size_t err_cap);
// The default folder of a plane's maps: next to the scene file (<file>_pbr/<object>), else the settings' folder.
void keyplane_pbr_default_dir(const char* scene_path, const char* object_name, char* out, size_t cap);

// --- "Recorte -> plano na câmera" ---
// Builds a plane from a mask (its matte layer `layer`, -1: the whole mask) and a camera (-1: the scene's tracking
// camera, else the active one): the plane object (named after the mask), parented, fitted, its material; the distance
// from the floor under the matte's lowest point at the current frame when the floor is in front of the camera (else
// 3 m). Returns the plane's object index, -1 with err.
int keyplane_from_mask(struct Scene* s, int mask, int layer, int camera, char* err, size_t err_cap);
// The distance estimate itself: where the ray of the matte's lowest point (its bottom-center, a foot) meets the floor
// z = 0, along the camera's view axis; 0 when it cannot tell.
float keyplane_floor_distance(const struct Scene* s, int plane, mat4 cam_world);
