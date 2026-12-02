// B5 (the last phase of the camera tracking like the RealScan's): what an ARCore take brings beyond the poses, for the
// scene on the PC. No UI here (also in the tests).
//   - the alignment: ARCore's world -> the clip's reconstruction space (a similarity from the frames with both
//     ARCore's pose and a solved camera; with the poses as priors the solve is already in ARCore's world);
//   - the planes (planos.json): the floor becomes the world's floor (Z up along its normal, the origin on it, 1 unit =
//     1 meter); the floor, the walls, the tables and the ceiling become shadow catchers;
//   - the depth maps (profundidade.bin): each map's camera in the reconstruction space (artake_depth_camera), fused by
//     track_reconstruct into the reference mesh (track_recon.c), denser and metric where the MVS has little;
//   - the light (luz.bin, ARCore's Environmental HDR as the RealScan records it): a sun towards the main light with
//     its color and intensity, and the World from the HDR cubemap (or the spherical harmonics) as an HDRI.
// Copied and adapted from the RealScan (core/rs_fuse.c, pc/light.c, pc/take_proc.c; same author, read only).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "artake.h"
#include "movieclip.h"

struct Scene;
struct Mesh;

// ARCore's world -> the reconstruction space: X_r = s Q X_a + T (Q row-major)
typedef struct ArTakeAlign {
    double s, Q[9], T[3];
    int frames;          // frames used (ARCore's pose and a solved camera, the outliers out)
    double rms;          // the camera centers' residual (reconstruction units)
    bool scale_known;    // the camera moved enough to measure s (else s = 1)
} ArTakeAlign;
// From the clip's solved camera (object 0) and the take's poses; false with fewer than 2 frames in common
bool artake_align(const ArTake* t, const MovieClip* c, ArTakeAlign* a);
void artake_align_point(const ArTakeAlign* a, const double Xa[3], double Xr[3]);
void artake_align_dir(const ArTakeAlign* a, const double da[3], double dr[3]); // rotation only
// ARCore's world -> the scene's world (the camera object's orientation after the alignment): a point, a direction
// (unit)
vec3 artake_world_point(const MovieClip* c, const ArTakeAlign* a, const double Xa[3]);
vec3 artake_world_dir(const MovieClip* c, const ArTakeAlign* a, const double da[3]);

// A depth map's (sensor) camera in the reconstruction space: x = R X + tr (row-major), x in reconstruction units (the
// map's meters times a->s). From the solved camera of its frame and ARCore's motion between that frame and the map;
// without a solved camera there, ARCore's pose through the alignment.
void artake_depth_camera(const ArTake* t, const MovieClip* c, const ArTakeAlign* a, const ArTakeDepth* d, double R[9],
                         double tr[3]);

// The floor in ARCore's world from the "chao" planes (the largest one and the others at its height and slope,
// weighted by their areas): its unit normal (up) and its point under the largest one's center. False without one.
bool artake_floor(const ArTakePlane* p, int n, double nrm[3], double pt[3]);
// The camera object's orientation from the floor: Z up along it, the origin at that point, X along the first solved
// camera's right, 1 unit = 1 meter (1 / a->s). False without a floor.
bool artake_orient_floor(MovieClip* c, const ArTakePlane* p, int n, const ArTakeAlign* a);

// The planes' meshes in the scene's world, one per group: 0 the floor (a 16 x 16 grid on the floor plane covering
// the floor polygons, the bundles and the camera's path), 1 the walls, 2 the tables, 3 the ceiling (their polygons;
// the extent's rectangle without one). out: 4 Meshes, reset here; a group without planes is left empty. Returns how many
// planes went in.
int artake_plane_meshes(const MovieClip* c, const ArTakePlane* p, int n, const ArTakeAlign* a, struct Mesh* out);

// --- Light ------------------------------------------------------------------------------------------------------------
// The ambient radiance of ARCore's spherical harmonics in a direction of ARCore's world (the HelloAR sample's basis:
// its irradiance factors divided by the cosine lobe's), clamped at 0
void artake_sh_radiance(const float sh[27], const double d[3], float out[3]);
// The HDR cubemap (OpenGL faces +X -X +Y -Y +Z -Z, half RGBA) in a direction of ARCore's world
void artake_cube_radiance(const uint16_t* cube, int n, const double d[3], float out[3]);
// What the scene takes from an estimate: the sun (world direction towards it, strength in W/m^2 = the brightest
// channel of the main light, its color) and the ambient (the mean radiance of the harmonics)
typedef struct ArTakeSun {
    vec3 dir;
    float strength, color[3], ambient[3];
} ArTakeSun;
void artake_light_sun(const MovieClip* c, const ArTakeAlign* a, const ArTakeLight* L, ArTakeSun* out);
// The environment as an equirectangular image of the scene's world (Cycles' mapping: u = -atan2(y, x) / 2pi + 0.5,
// v = atan2(z, hypot(x, y)) / pi + 0.5, top row first), RGBA floats W x H: the cubemap where there is one, else the
// harmonics
void artake_light_hdri(const MovieClip* c, const ArTakeAlign* a, const ArTakeLight* L, const uint16_t* cube, int W,
                       int H, float* rgba);

// --- The scene -------------------------------------------------------------------------------------------------------
enum { ARSCENE_ORIENT = 1, ARSCENE_PLANES = 2, ARSCENE_LIGHT = 4, ARSCENE_ALL = 7 };
typedef struct ArSceneReport {
    ArTakeAlign align;
    bool oriented;
    int planes;          // planes into the scene
    int objects;         // objects made
    bool light, hdri;
    ArTakeSun sun;
    char hdri_path[1024];
    char message[320];
} ArSceneReport;
// For a clip opened from a take (MovieClip.artake) and solved: the orientation from the floor (the scene camera's
// keys again), the planes as shadow catchers ("Chão do ARCore", "Paredes do ARCore"...) and the light ("Sol do ARCore"
// and the World with the HDRI written to hdri_dir, or the take's folder, as luz_arcore.hdr). False when nothing was
// done (r->message says why).
bool artake_setup_scene(struct Scene* s, int clip_index, int what, const char* hdri_dir, ArSceneReport* r);
