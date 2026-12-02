// After Effects bridge (plan item I40): a .jsx script that, run in After Effects (File > Scripts > Run Script File),
// makes a comp of the render's size, frame rate and frame range with the scene's camera and a null per object (the
// selected ones, or every one that isn't the camera), each with a key per frame. Written from After Effects' scripting
// model (comp, layers.addCamera / addNull, setValuesAtTimes), not from any exporter's code.
//
// Space: After Effects' x right, y down, z into the screen, in pixels: (x, y, z) = (X, -Z, Y) * pixels_per_meter, plus
// the comp's center on x and y. The camera is auto-oriented to its Point of Interest (a point 10 m ahead of it on its
// view axis) and its roll goes to Z Rotation; its zoom is width * lens / sensor width (the horizontal sensor fit).
// The nulls carry the position only.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "io_formats.h"

extern const IoFormat g_io_aejsx;

// The script into a buffer (malloc'd, NUL-terminated); camera: an object index (-1: the render's camera), objects /
// n: the nulls (NULL: the selected objects other than the camera). NULL without memory or without a camera.
char* aejsx_build(Scene* s, int camera, const int* objects, int n, float pixels_per_meter, int frame_start, int frame_end);
