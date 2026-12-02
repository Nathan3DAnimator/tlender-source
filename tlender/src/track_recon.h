// Reconstruction of the tracked scene from the solved footage: a dense point cloud by multi-view stereo and a mesh with
// the footage's colors, the floor as a shadow catcher plane. No UI here (also in the tests); no scene in
// track_reconstruct (a worker thread runs it on its copy of the clip).
//
// Depth maps of reference frames spread over the solve, each against neighbors picked among every solved frame (a
// baseline of a few degrees): plane sweep over inverse depths (the footage undistorted and reduced, zero-mean
// normalized cross-correlation over a 7x7 window, the mean of the best half of the neighbors), semi-global
// aggregation along 8 directions (textureless parts take the depth of their surroundings), winner takes all with a
// parabola and a uniqueness check, small islands removed. The dense cloud: the depths that other maps confirm (the
// same point within the planes' precision). Fused in a truncated signed distance grid (TSDF) around the cloud, small
// holes closed, the surface extracted by surface nets, the small pieces (noise) removed, smoothed, colored per vertex
// by the views that see it weighted by how frontal they are.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "movieclip.h"

struct Scene;
struct Mesh;

enum { RECON_DRAFT, RECON_MEDIUM, RECON_HIGH, RECON_MAX, RECON_QUALITY_COUNT };

typedef struct ReconSettings {
    int quality;         // the preset the next five came from (RECON_*; the UI's Quality)
    int keyframes;       // density: reference views with a depth map (16)
    int width;           // depth map width in pixels (400)
    int depth_planes;    // (96)
    int neighbors;       // views each reference is compared with (5)
    int grid;            // mesh resolution: TSDF cells along the longest side (200)
    float min_ncc;       // a depth is kept when its own match is at least this good (0.2)
    int smooth;          // Taubin smoothing passes of the mesh (2)
    int fill_holes;      // voxel passes closing the small holes (2)
    float clean;         // noise: pieces with fewer faces than this percent of the mesh are removed (1)
    int min_views;       // a depth stays when this many other depth maps confirm it (2)
    bool colors;         // vertex colors from the footage (true)
    bool catcher;        // the reconstruction is a shadow catcher (true)
    bool arcore_depth;   // a clip opened from an ARCore take with depth maps (B5): the mesh from ARCore's depth fused
                         // in the TSDF (metric, dense where the MVS has little texture) instead of the MVS (true)
} ReconSettings;
void recon_settings_default(ReconSettings* s);
// The quality preset: keyframes, width, planes, neighbors and grid (the rest stays).
void recon_settings_quality(ReconSettings* s, int quality);

typedef struct ReconReport {
    int depth_maps;
    int points;          // valid depths of the maps
    int dense_points;    // the ones other maps confirmed (the dense cloud)
    int vertices, faces;
    int removed_faces;   // noise pieces
    double seconds;
    bool arcore;         // the depth came from the ARCore take (depth_maps: its maps fused)
    char message[256];
} ReconReport;

// Reconstructs a clip's camera solution into a mesh (world space through the camera's orientation). A clip from an
// ARCore take with depth maps (and arcore_depth): its maps fused instead (the RealScan's rs_fuse: per pixel weights
// from ARCore's confidence, the viewing angle, the depth edges and the neighbors' agreement; a TSDF whose truncation
// follows the depth's noise, sigma(z) = 2 mm + 6 mm z^2, with the free space the maps saw; the same surface nets,
// cleanup and colors), the MVS when that fails. The mesh is
// built in `out` (a reset Mesh), with a "Col" point color attribute when asked. Progress to the task of the thread
// (tasks.h); *cancel stops it.
bool track_reconstruct(MovieClip* c, const ReconSettings* s, struct Mesh* out, volatile int* cancel, ReconReport* r);
// The same into a new scene object "Reconstrução" with a material reading the colors; its index or -1.
int track_reconstruct_object(struct Scene* s, int clip_index, const ReconSettings* set, volatile int* cancel,
                             ReconReport* r);
// A reconstructed mesh into the scene: the object "Reconstrução" with its material (the mesh is moved: m is left
// empty); its index or -1.
int track_recon_add_object(struct Scene* s, struct Mesh* m, bool catcher);
// A ground plane at the floor (z 0 after the orientation) covering the bundles under the camera, a shadow catcher;
// its object index or -1.
int track_ground_plane(struct Scene* s, int clip_index);
// The ground plane's mesh alone (world), and that mesh into the scene as "Chão do tracking" (moved).
bool track_ground_mesh(const MovieClip* c, struct Mesh* out);
int track_ground_add_object(struct Scene* s, struct Mesh* m);
// The bundles as a point cloud object (one small triangle pair per bundle, hidden from the render); index or -1.
int track_bundles_object(struct Scene* s, int clip_index);

// One depth map of a solved frame (tests): depth along the camera's z per pixel of a w x h grid over the frame
// (0 where unknown; no consistency check). Returns false when the frame is not solved.
bool track_depth_map(MovieClip* c, int frame, const ReconSettings* s, float* depth, int* w, int* h);
