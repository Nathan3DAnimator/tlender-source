// The viewport's depth of field (renderer_dof.c draws it): whether a 3D view shows its camera's depth of field, and the
// circle of confusion in the view's pixels from the camera's thin lens, the same as the render's (camera.h:
// camera_blur_mm, the kernel's lens radius f / 2N). No GPU: also in the tests.
#pragma once
#include <stdbool.h>

#include "scene.h"
#include "view3d.h"

typedef struct DofViewParams {
    // Blur circle diameter in the view's framebuffer pixels at a distance d (m) along the view axis, signed (< 0 in front
    // of the focus): coc0 + coc_d * d + coc_inv / d.
    float coc0, coc_d, coc_inv;
    float focus;        // the focus distance (m)
    int blades;         // the bokeh's corners (< 3 round)
    float rotation;     // radians
    float ratio;        // anamorphic: > 1 tall bokeh
    int camera;         // the camera object
} DofViewParams;

// The view looks through the scene camera, which has depth of field (not panoramic), in a shading that shows it
// (Material Preview; Solid with ViewShading.dof; not with X-ray). pw: the view's width in framebuffer pixels.
bool dof_view_params(const Scene* s, const View3D* v, int pw, DofViewParams* out);
// The signed diameter (framebuffer pixels) at distance d.
float dof_view_coc(const DofViewParams* p, float d);
