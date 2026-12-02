// The camera's interactive helpers in the 3D view: the focus eyedroppers (a surface gives the focus distance, an
// object becomes the focus object) and dragging the focus plane along the camera's axis. The drawing is in
// ui_camera.c (2D: guides, passepartout, name, the handle) and renderer_camera.c (3D: the focus plane and the depth of
// field's limits).
#ifndef TL_APP_CAMERA_H
#define TL_APP_CAMERA_H

#include "app.h"

typedef enum CamPick { CAM_PICK_NONE = 0, CAM_PICK_DISTANCE = 1, CAM_PICK_OBJECT = 2 } CamPick;

// The camera whose focus helpers the view shows: the scene camera while looking through it, else the active object
// when it is a selected camera. -1: none.
int app_camera_of_view(const App* app);
// The focus handle of camera ci on screen (the focus point on its view axis); false when it is not drawn.
bool app_camera_focus_handle(App* app, int ci, float* hx, float* hy);
// Starts an eyedropper (the next click in the 3D view).
void app_camera_pick_begin(App* app, int pick);
// The eyedroppers and the focus drag; true when the mouse event was theirs (input.c, before the other tools).
bool app_camera_input(App* app, float mx, float my, bool hover, bool keys_ok);

#endif
