// Transform manipulators, like Blender's Move / Rotate / Scale / Transform gizmos: screen-sized handles around
// the pivot, their hit testing and the transform a drag on each handle produces (written into the View3D modal
// state, so app.c applies it exactly like a G / R / S transform).
#pragma once
#include <stdbool.h>

#include "view3d.h"

// Which handle sets are shown (flags; the Transform tool shows all three).
enum { MANIP_MOVE = 1, MANIP_ROTATE = 2, MANIP_SCALE = 4, MANIP_ALL = 7 };

typedef enum ManipPart {
    MP_NONE = -1,
    MP_MOVE_X = 0, MP_MOVE_Y, MP_MOVE_Z,    // arrows
    MP_MOVE_YZ, MP_MOVE_ZX, MP_MOVE_XY,     // plane squares (named by the plane; normal = X, Y, Z)
    MP_MOVE_VIEW,                           // center ball: free move in the view plane
    MP_ROT_X, MP_ROT_Y, MP_ROT_Z,           // axis rings
    MP_ROT_VIEW,                            // outer white ring: about the view axis
    MP_ROT_TRACKBALL,                       // inside the rings: free rotation
    MP_SCALE_X, MP_SCALE_Y, MP_SCALE_Z,     // lines with boxes
    MP_SCALE_YZ, MP_SCALE_ZX, MP_SCALE_XY,  // plane squares
    MP_SCALE_VIEW,                          // center ball and outer ring: uniform
    MP_COUNT
} ManipPart;

// Layout in gizmo units (1 = Gizmo Size pixels on screen).
typedef struct ManipLayout {
    float ball_r;                   // center ball
    float arrow_start, arrow_end;   // move arrows (cone head included)
    float head_len, head_w;         // cone: length and half width
    float box_start, box_at, box_r; // scale lines: start, box center, box half size
    float plane_lo, plane_hi;       // plane squares along both axes
    float ring_r;                   // axis rings (and the trackball area)
    float view_ring_r;              // outer white ring
} ManipLayout;

typedef struct Manip {
    int kinds;          // MANIP_* flags
    vec3 pivot;
    vec3 axis[3];       // orientation, unit world vectors (Global or Local)
    float size;         // UI pixels per gizmo unit (Preferences > Viewport > Gizmo Size, scaled)
    float pick_px;      // hit tolerance of lines and arrows, UI pixels (rings get more)
    ManipLayout lay;
    // Derived by manip_setup
    float cx, cy;       // pivot on screen
    float unit;         // world length of one gizmo unit at the pivot
    vec3 to_eye;        // unit vector from the pivot toward the viewer
    float axis_vis[3];  // 0..1: arrows and boxes fade out when the axis points at the viewer
    float plane_vis[3]; // 0..1: plane squares fade out when seen edge-on (index = normal axis)
} Manip;

// False when the pivot is behind the viewer.
bool manip_setup(Manip* g, const View3D* v, int kinds, vec3 pivot, const vec3 axes[3], float size_px, float pick_px);
// Screen position of pivot + sum(off[i] * axis[i]) * unit. False behind the viewer.
bool manip_point(const Manip* g, const View3D* v, float a, float b, float c, float* x, float* y);
// Samples a ring of the given radius (gizmo units) around an axis: n points with a front-half flag each.
void manip_ring(const Manip* g, const View3D* v, int axis, float radius, int n, float* xs, float* ys, bool* front);
// Projected corners of a plane square (normal axis n), counterclockwise.
bool manip_plane_quad(const Manip* g, const View3D* v, int n, float xs[4], float ys[4]);
ManipPart manip_hit(const Manip* g, const View3D* v, float mx, float my);
bool manip_part_visible(const Manip* g, ManipPart part);

ModalMode manip_part_mode(ManipPart part);
int manip_part_axis(ManipPart part); // axis (or plane normal) of a handle, -1 for the view handles
bool manip_part_is_plane(ManipPart part);

// Drag: call after view3d_modal_begin (the pivot is v->pivot); update recomputes the transform every frame.
void manip_drag_begin(View3D* v, const Manip* g, ManipPart part, float mx, float my);
void manip_drag_update(View3D* v, float mx, float my, bool snap);
