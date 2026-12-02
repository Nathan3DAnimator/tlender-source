// The camera's helpers for the viewport and the render window, without GPU or ImGui (also in the tests): the camera
// frame and the focus plane in the world, the depth of a point along the camera (the focus eyedropper, dragging the
// focus), the composition guides' lines and the render window's image rectangle on whole pixels.
#ifndef TL_CAMERA_VIEW_H
#define TL_CAMERA_VIEW_H

#include <stdbool.h>

#include "scene.h"

// Corners of the camera's frame at a depth (m) along its view axis, for an image of w x h: (-x, -y), (+x, -y),
// (+x, +y), (-x, +y) of the frame, in the world (the shift included). False for a panoramic camera.
bool camera_plane_corners(const Scene* s, int ci, int w, int h, float depth, vec3 out[4]);
// The camera's shape as the viewport draws it (Blender's BKE_camera_view_frame_ex): the frame's corners q (at the
// depth its lens gives, for the render's aspect, its shift and display size), the point the lines to the corners start
// from and the triangle on top, in the world. The 3D view picks a camera on the same lines (view3d.c).
void camera_display_shape(const Scene* s, int ci, vec3 q[4], vec3* origin, vec3 tri[3], float* fac_out);
// Distance of a world point along the camera's view axis (what Cycles focuses at).
float camera_point_depth(const Scene* s, int ci, vec3 p);
// The camera's world frame: position, right, up and forward (unit; it looks down its local -Z).
void camera_world_frame(const Object* cam, vec3* pos, vec3* right, vec3* up, vec3* fwd);

// A composition guide's lines in the frame's normalized coordinates (0..1, x right, y down), for the frame's aspect:
// up to 8 segments (x0, y0, x1, y1) of the guides in `mask` (CAM_GUIDE_*). Returns the segment count.
int camera_guide_lines(uint32_t mask, float aspect, float (*seg)[4], int cap);

// The render window: where the image goes in the available area (screen pixels). zoom 0 fits the image (whole
// zoom factors when it is smaller than the area, so pixels stay square and sharp); pan moves it. The position is
// rounded to whole pixels (a half pixel offset blurs every pixel with its neighbor) and `nearest` asks for the
// nearest-pixel sampler whenever the image is enlarged (zoom >= 1); smaller, the texture's mipmaps filter it.
typedef struct RenderDisplay {
    float x, y, w, h; // top-left and size on screen
    float zoom;
    bool nearest;
} RenderDisplay;
RenderDisplay render_display_fit(int img_w, int img_h, float avail_w, float avail_h, float origin_x, float origin_y,
                                 float zoom, float pan_x, float pan_y);

#endif
