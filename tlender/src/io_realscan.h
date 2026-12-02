// RealScan camera tracking import (File > Import > RealScan tracking): reads the tracking.json (or .rstrack, the same
// JSON) the RealScan PC app exports and builds the Tlender's own tracking scene from it, no re-solve:
//   - a Movie Clip of the shot's video with the solved lens (Brown-Conrady k1 k2 p1 p2, the optical center, the pixel
//     aspect; 36 mm sensor fitted horizontally), the camera solution of every frame (ReconCamera, world Z up, meters)
//     and the tracked points as trackers with their 2D markers and 3D bundles (the best ones by error);
//   - Setup Tracking Scene: the "Câmera do tracking" with the lens and keys on every frame, the clip as its background
//     image (shown undistorted), the scene's resolution, frame rate and range from the shot;
//   - the reference geometry: the floor (a shadow catcher), walls and tables (planes the ARCore found), the simple
//     mesh of the shot (a shadow catcher) and the solve's points (crosses + a few empties to snap to).
// The RealScan's solve already put the world Z up in meters (the ARCore's scale), so the reconstruction space is the
// world (TrackObject.orient = identity). Format: docs/PROTOCOLO.md of the RealScan repository ("realscan_tracking", v1).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "io_formats.h"

extern const IoFormat g_io_realscan;

// True when the file is a RealScan tracking JSON (checks the "formato" key).
bool realscan_is_file(const char* path);
// Imports into s (adds the clip, the camera and the objects). False with a translated message in err.
bool realscan_import_file(struct Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
// Command line (no window): tlender --realscan <tracking.json> --save <file.tlend>. Returns the exit code.
int realscan_convert_cli(const char* json_path, const char* out_tlend);
