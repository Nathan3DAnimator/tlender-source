// The shot's light and look, estimated from the solved footage, for the CG to sit in the plate (no UI; also in the
// tests):
//   - the sun's direction from the shadows on the reconstructed surfaces (the direction whose rays from the shadowed
//     points hit the geometry and from the lit ones don't), its strength and the sky's from the lit / shadowed
//     brightness of the ground (an assumed ground albedo);
//   - an approximate environment (HDRI) from the footage's pixels mapped to their directions from the cameras,
//     holes filled, scaled to the sky's brightness;
//   - the grain (noise level and size), the softness (a Gaussian blur's sigma) and the color of the light (white
//     patch) for the composition.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "movieclip.h"

struct Scene;

typedef struct LookSettings {
    int frames;            // keyframes sampled (6)
    bool hdri;             // make the environment (true)
    int hdri_width;        // equirectangular width (512)
    float ground_albedo;   // assumed reflectance of the ground (0.25)
    char hdri_dir[TL_CLIP_PATH_LEN]; // folder of the .hdr ("" : the system's temporary folder)
} LookSettings;
void look_settings_default(LookSettings* s);

// Estimates the clip's look (ClipLook) from its solved camera and the scene's shadow catchers (the reconstruction and
// the ground: receivers and occluders). msg: what was found. Progress to the busy task.
bool track_estimate_look(struct Scene* s, int clip_index, const LookSettings* set, volatile int* cancel, char* msg,
                         size_t msg_cap);
// The same without a scene (a worker thread): the receivers and occluders are the given meshes, in the world (their
// render triangles: mesh_rebuild done).
struct Mesh;
bool track_estimate_look_meshes(MovieClip* c, const LookSettings* set, const struct Mesh* const* meshes, int n,
                                volatile int* cancel, char* msg, size_t msg_cap);
// The light of the look into the scene: a sun ("Sol do tracking", made when missing) and the World (the HDRI, or the
// sky color), the Standard view transform the plate is in. False without an estimated look.
bool track_apply_light(struct Scene* s, int clip_index);

// --- Pieces (tests) ------------------------------------------------------------------------------------------------
// Noise standard deviation per channel (linear) and its size (pixels) from the flat parts of an RGB image.
void look_grain(const float* rgb, int w, int h, float sigma[3], float* size);
// The Gaussian sigma (pixels) of an image's edges (re-blur ratio on the strongest edges); 0 when no edges.
float look_blur(const float* gray, int w, int h);
// Best sun direction (world, unit) for shadowed / lit samples (points, normals) against a triangle soup; returns the
// agreement (0..1) and writes the direction. Directions on the upper hemisphere (z > 0).
float look_sun_vote(const vec3* pts, const vec3* nrm, const bool* shadow, int n, const vec3* tri_v, int nv,
                    const uint32_t (*tri)[3], int nt, vec3* sun_dir);
