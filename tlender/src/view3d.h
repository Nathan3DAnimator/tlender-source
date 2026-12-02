// 3D viewport: Blender-style navigation, picking and the modal G/R/S transform math.
#pragma once
#include <stdbool.h>

#include "math3d.h"
#include "numinput.h"
#include "overlay.h"
#include "scene.h"
#include "ui_toolbar_layout.h"

typedef enum ModalMode { MODAL_NONE = 0, MODAL_GRAB, MODAL_ROTATE, MODAL_SCALE } ModalMode;
// What a view shows of the deformed meshes while animating (View3D.anim_proxy).
typedef enum ViewProxy { PROXY_OFF = 0, PROXY_REDUCED, PROXY_BONES_ONLY, PROXY_COUNT } ViewProxy;
typedef enum NavMode { NAV_NONE = 0, NAV_ORBIT, NAV_PAN, NAV_ZOOM } NavMode;
// Interaction modes (Blender's): Edit for meshes and armatures, Pose for armatures, Weight Paint for meshes.
typedef enum ObjectMode {
    MODE_OBJECT = 0, MODE_EDIT, MODE_POSE, MODE_WEIGHT_PAINT, MODE_SCULPT, MODE_SCULPT_CURVES,
    MODE_TEXTURE_PAINT, // the Texturing (app_texpaint.c): painting the texture sets of a mesh
    MODE_VERTEX_PAINT,  // painting the active color attribute of a mesh (vpaint.h)
    MODE_PAINT_GPENCIL, // Grease Pencil Draw Mode (gpencil_draw.h)
    MODE_EDIT_GPENCIL,  // Grease Pencil Edit Mode, by whole strokes (gpencil_edit.h)
    MODE_COUNT
} ObjectMode;

#define AXIS_CUSTOM 3 // constraint along View3D.custom_axis (e.g. the extrusion normal)

// Drag on a transform manipulator handle (manip.c); part is -1 for G / R / S from the keyboard.
typedef struct ManipDrag {
    int part;            // ManipPart
    bool fallback;       // handle seen edge-on: screen-space drag instead of the exact 3D one
    vec3 start;          // move: start hit on the plane; rotate (edge-on ring): grabbed ring point
    float t0;            // move along an axis: line parameter at the start
    float sdx, sdy;      // unit screen direction: axis (scale) or ring tangent (edge-on rotate)
    float start_angle;   // rotate: raw angle at the start
    float angle, last;   // rotate: accumulated angle and the last raw angle
    float shown_angle;   // rotate: current angle after snapping (drawn as a pie)
    float size, ring_px; // pixels per gizmo unit, ring radius in pixels
} ManipDrag;

typedef struct View3D {
    // Orbit camera
    vec3 target;
    float dist;
    float yaw, pitch; // radians; eye = target + dist * dir(yaw, pitch)
    float fov;        // vertical, radians
    bool ortho;
    bool auto_ortho;  // switched to ortho by a numpad view; orbiting returns to perspective
    const char* view_name;

    // Viewport rectangle in UI (logical) pixels
    float x, y, w, h;
    float fb_scale_x, fb_scale_y;

    // Derived every frame
    mat4 view, proj, viewproj, inv_viewproj;
    vec3 eye, right, up, forward;

    // Interaction
    NavMode nav;
    ModalMode modal;
    int axis; // -1 none, 0 X, 1 Y, 2 Z, AXIS_CUSTOM
    int plane; // Shift+X/Y/Z: the two other axes at once (the excluded axis), -1 none
    bool trackball; // rotate: free rotation from the mouse motion (R pressed again, as in Blender)
    vec3 custom_axis;
    const char* custom_axis_name;
    vec3 pivot;
    float start_mx, start_my;
    float start_angle, start_len;
    // Current modal transform, applied around the pivot
    vec3 xf_delta;
    mat4 xf_rot;
    float xf_factor;
    vec3 xf_scale;    // scale factor along each orientation axis
    vec3 orient[3];   // constraint axes X/Y/Z of the orientation in use (unit; Gimbal's are not orthogonal)
    // Orientation slots of the constraint keys (Blender's t->orient): 0 unconstrained, 1 the scene's, 2 the alternate
    // one (Global, or Local when the scene's is Global). X / Y / Z cycle 1, 2, off on the same axis.
    int orient_cur;
    int orient_type[3];       // TransformOrientation of each slot
    vec3 orient_slot[3][3];
    // The current transform along orient[], so that each element can apply it along its own axes (Local with several
    // objects, Normal with Individual Origins): xf_axes says these are valid (a constraint on orient[]).
    bool xf_axes;
    vec3 xf_coord;      // move: delta = sum of xf_coord[i] * orient[i]
    int xf_rot_axis[2]; // rotate: R(orient[xf_rot_axis[0]], xf_ang[0]) * R(orient[xf_rot_axis[1]], xf_ang[1]); -1 unused
    float xf_ang[2];
    // Rotate about one axis (free or constrained): the axis and the angle turned so far, past 180 degrees (the turns
    // are counted as the mouse goes round, as Blender's); the falloffs scale it per vertex (Twist). 0: not one axis.
    vec3 xf_turn_axis;
    float xf_turn_angle;       // about xf_turn_axis (signed, snapped)
    float xf_turn, xf_turn_raw; // the mouse's turns so far
    ManipDrag manip;
    char header[320];

    bool show_grid;
    int shading;      // ViewportShading (overlay.h): Wireframe, Solid, Material Preview or Rendered, per 3D viewport
    int shading_prev; // the one before (Shift+Z toggles back to it)
    bool xray;        // see-through meshes (Alt+Z): transparent solid, occluded elements selectable
    int solid_color;  // SolidColor (overlay.h): Solid shading colors (Material, Object, Single, Random, Texture...)
    // Shading options, overlays and gizmos of the view (Blender's popovers; overlay.h). Saved with the view in the
    // .tlend ("viewopts").
    ViewShading shade;
    ViewOverlays ov;
    ViewGizmos gz;
    float grid_fade;
    // Bone overlays (Blender's Viewport Overlays popover), per 3D viewport. show_bones off hides the armatures (not
    // clickable either) outside their Edit Mode. bones_over draws the bones over the meshes, the hidden parts at
    // bones_over_alpha, and they win the clicks, like In Front. fade_geometry: in Pose Mode the meshes fade toward
    // the background by fade_alpha (Blender's Fade Geometry).
    bool show_bones, bones_over, fade_geometry;
    bool show_gp_onion; // Grease Pencil onion skins (Blender's overlay)
    // The bones' colors (sets, custom) in Object Mode too; off: only in Pose Mode, so the mode shows at a glance (#141)
    bool bone_colors_object;
    float bones_over_alpha, fade_alpha;
    // While animating (playback, a transform in Pose Mode) the deformed meshes show as a reduced proxy or not at all
    // (ViewProxy; the bones stay), per view.
    int anim_proxy;

    // Looking through the scene camera (Numpad 0); any navigation leaves this view.
    bool camera_view;
    float cam_half_w, cam_half_h; // tangents of the render's half field of view (m when orthographic)
    float cam_roll;               // the camera's roll about its view axis (the view keeps it)
    float cam_off_x, cam_off_y;   // its shift, in the half sizes' units (camera.h)
    bool cam_ortho;               // an orthographic camera: the view is orthographic while looking through it
    float cam_clip_start, cam_clip_end;
    float cam_view_hw, cam_view_hh; // half sizes the view shows around the frame's center (view3d_update)
    float saved_fov;
    float frame_w, frame_h;       // camera frame size in UI pixels (computed by view3d_update)
    // The side panel (N): open, width and tab (SideTab below) of this view; side_cover is what it covered of the
    // view's right side when last drawn (the navigation gizmo goes left of it, as in Blender).
    SidePanelState side;
    float side_cover;
    // Local View (Blender's Numpad /): only the objects whose Object.local_views has local_bit show and pick here (0: off);
    // the view it left (orbit, distance, perspective) comes back when it ends.
    uint32_t local_bit;
    vec3 local_target;
    float local_dist, local_yaw, local_pitch;
    bool local_ortho;
    // The camera frame fills the view exactly (no passepartout margin): the playblast draws the camera's image.
    bool cam_exact;
    // Values typed during G / R / S (numinput.h): while active they replace the mouse (view3d_modal_numinput).
    NumInput num;
    // Looking through the camera, the wheel zooms the view of the frame and Shift+middle drag moves it without
    // leaving the camera (Blender's camzoom / camdx, camdy): cam_zoom > 1 is closer, cam_pan_* in units of the half
    // height the view shows at zoom 1. frame_cx / frame_cy: the frame's center on screen (view3d_update).
    float cam_zoom, cam_pan_x, cam_pan_y;
    float frame_cx, frame_cy;
    float cam_view_cx, cam_view_cy; // the view's center minus the frame's, in the tangent plane (as cam_view_hw)
    // The header's width right of its menus (ui.c, last frame): they collapse into one when the rest wouldn't fit.
    float header_rest;
} View3D;

// The selection masks (plan item MI9; the Status Line): the kinds of object a click or a box doesn't select, as bits
// 1 << ObjectType. One for the program (not saved): 0 selects everything, as always.
void view3d_set_select_mask(unsigned off_types);
unsigned view3d_select_mask(void);
bool view3d_type_selectable(int type);

// The object shows in the view (Local View leaves the others out).
static inline bool view3d_shows(const View3D* v, const Object* o) { return !v->local_bit || (o->local_views & v->local_bit) != 0; }

// The tabs of a 3D view's side panel (View3D.side.tab; ui.c's draw_view_sidebar).
typedef enum SideTab { SIDE_ITEM = 0, SIDE_TOOL, SIDE_VIEW, SIDE_RIG, SIDE_SCULPT, SIDE_RETOPO, SIDE_TEXPAINT, SIDE_LIGHTING,
                       SIDE_RIGPANEL, SIDE_FACE, SIDE_SCRIPTS, SIDE_POSEDRAG /* the optional Pose by dragging tool (ui_pose_drag.c) */, SIDE_LOOKDEV /* I43 */, SIDE_TAB_COUNT } SideTab;

void view3d_enter_camera(View3D* v, vec3 pos, vec3 forward, float half_w, float half_h);
// Through a camera with roll (its up), shift (off_*), orthographic or not and its clipping range (camera.h).
void view3d_enter_camera_ex(View3D* v, vec3 pos, vec3 forward, vec3 up, float half_w, float half_h, float off_x,
                            float off_y, bool ortho, float clip_start, float clip_end);
void view3d_leave_camera(View3D* v);

void view3d_init(View3D* v);
void view3d_set_rect(View3D* v, float x, float y, float w, float h, float fb_sx, float fb_sy);
void view3d_update(View3D* v);

bool view3d_contains(const View3D* v, float mx, float my);
// World -> UI pixel coordinates. Returns false when the point is behind the camera.
bool view3d_project(const View3D* v, vec3 p, float* sx, float* sy);
void view3d_ray(const View3D* v, float mx, float my, vec3* origin, vec3* dir);
// Visible world size of one UI pixel at the given point.
float view3d_pixel_size(const View3D* v, vec3 p);

void view3d_orbit(View3D* v, float dx, float dy);
// Orbit that keeps pivot fixed on screen (Orbit Around Selection).
void view3d_orbit_around(View3D* v, float dx, float dy, vec3 pivot);
// Zoom toward a screen point (Zoom to Mouse Position).
void view3d_zoom_at(View3D* v, float factor, float mx, float my);
void view3d_pan(View3D* v, float dx, float dy);
// Walk navigation: turn the view around the eye (pixels, like view3d_orbit), and move the eye by meters along the
// view direction, the level right direction and the world's up (Z).
// Both keep the camera view (the caller moves the camera object to the view, see view3d_camera_matrix).
void view3d_look(View3D* v, float dx, float dy);
void view3d_walk(View3D* v, float forward, float right, float up);
// World matrix of a camera placed at the view (+X right, +Y up, looking down -Z), no scale.
mat4 view3d_camera_matrix(const View3D* v);
void view3d_zoom(View3D* v, float factor);
// Numpad-style preset views: 1 front, 3 right, 7 top; opposite=true for Ctrl variants.
void view3d_axis_view(View3D* v, int numpad, bool opposite);
void view3d_frame_bounds(View3D* v, vec3 bmin, vec3 bmax);

// Object under the mouse. Meshes: ray hit, or an edge within a few pixels (more in X-ray). Cameras and lights:
// their projected wireframe within tolerance_px, the camera frame or the light disc. -1 when nothing.
int view3d_pick(const View3D* v, const Scene* s, float mx, float my);
int view3d_pick_ex(const View3D* v, const Scene* s, float mx, float my, float tolerance_px);
// Every object under the mouse (at most max), front to back: exact hits by depth (all meshes along the ray), then the
// near ones by screen distance. Repeated clicks on one spot cycle through them, as in Blender.
int view3d_pick_all(const View3D* v, const Scene* s, float mx, float my, float tolerance_px, int* out, int max);
// Wireframe of camera and light gizmos in object space (same shapes the viewport draws). Returns the
// number of segments written (2 points each), at most max_segments.
int view3d_gizmo_segments(ObjectType type, vec3* points, int max_segments);

// Modal transform: begin, recompute from the mouse every frame, then apply to points.
void view3d_modal_begin(View3D* v, ModalMode mode, vec3 pivot, float mx, float my);
// The orientations of the constraint keys: the scene's (types[0], axes[0]) and the alternate one (call after begin).
void view3d_modal_set_orientations(View3D* v, const int types[2], const vec3 axes[2][3]);
void view3d_modal_compute(View3D* v, float mx, float my, bool snap);
void view3d_modal_toggle_axis(View3D* v, int axis);
// Shift+X / Y / Z: move or scale in the plane of the two other axes, or rotate about both of them (the mouse's
// horizontal motion turns about the first, the vertical about the second). Again: off.
void view3d_modal_toggle_plane(View3D* v, int excluded_axis);
// G / R / S during a transform: switch to that mode from the current mouse position (the transform starts over).
// R during a rotation toggles the trackball instead.
void view3d_modal_switch(View3D* v, ModalMode mode, float mx, float my);
void view3d_modal_finish(View3D* v);
vec3 view3d_modal_apply_point(const View3D* v, vec3 p);
// The current transform of an element whose own constraint axes are axes (NULL: orient[]): p -> c + lin * (p - c) +
// delta about the element's center c.
void view3d_modal_xf(const View3D* v, const vec3* axes, mat4* lin, vec3* delta);
// TransformOrientation of the constraint in use (the unconstrained transform: the scene's).
int view3d_modal_orientation(const View3D* v);
// Per-axis scale factors of the current transform (1 on unconstrained axes), along the orientation axes.
vec3 view3d_modal_scale_factors(const View3D* v);
// The typed values (View3D.num) applied to the transform: true when they replaced the mouse (the header then shows
// them). The number of values follows the constraint (one along an axis, two in a plane, three free).
bool view3d_modal_numinput(View3D* v);
// The camera view's zoom and pan (the wheel, Ctrl+middle drag and Shift+middle drag through the camera): the frame
// stays, the view gets closer to it or moves over it. zoom_at keeps the point under (mx, my) in place.
void view3d_camera_zoom(View3D* v, float factor, float mx, float my);
void view3d_camera_pan(View3D* v, float dx, float dy);
void view3d_camera_view_reset(View3D* v);
