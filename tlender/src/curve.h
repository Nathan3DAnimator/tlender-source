// Curve objects (Blender's legacy Curve datablock): Bezier, Poly and NURBS splines with tilt and radius per point,
// and their geometry (offset, extrude, round bevel or a bevel object, taper, fill). No UI: the app, the file formats
// and the tests use it.
//
// The evaluation is Blender's displist path (BKE_curve_bevelList_make + evaluate_curve_type_object +
// mesh_nurbs_displist_to_mesh), checked against Blender 5.1's obj.to_mesh() (tools/curve_ref.py): Bezier segments by
// forward differencing, NURBS sampled per knot span (5.x), the double points dropped, the twist methods (Minimum,
// Tangent, Z-Up), tilt and radius interpolations, the bevel profile of each fill mode, caps, 2D fills (front / back
// faces with holes) and the UV map the same as Blender's.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"
#include "mesh.h"

#define TL_CURVE_NAME_LEN 64
#define TL_CURVE_MAX_RESOLU 1024    // resolution of a spline (Blender's soft maximum is 64, hard 1024)
#define TL_CURVE_MAX_BEVEL_RESOLU 32
#define TL_CURVE_MAX_ORDER 6

// Spline types: Blender's CU_POLY, CU_BEZIER, CU_NURBS (the same numbers, as the .blend files store them).
typedef enum CurveSplineType { CURVE_POLY = 0, CURVE_BEZIER = 1, CURVE_NURBS = 4 } CurveSplineType;
// Bezier handle types: Blender's HD_FREE, HD_AUTO, HD_VECT, HD_ALIGN (and HD_AUTO_ANIM, which files may hold: auto
// handles kept flat in Y at extremes, as Blender evaluates them).
typedef enum CurveHandleType {
    CV_HANDLE_FREE = 0,
    CV_HANDLE_AUTO = 1,
    CV_HANDLE_VECTOR = 2,
    CV_HANDLE_ALIGNED = 3,
    CV_HANDLE_AUTO_CLAMPED = 4,
    CV_HANDLE_COUNT
} CurveHandleType;
// Twist method of 3D curves (Blender's CU_TWIST_*).
typedef enum CurveTwist { CURVE_TWIST_Z_UP = 0, CURVE_TWIST_MINIMUM = 1, CURVE_TWIST_TANGENT = 2 } CurveTwist;
// Tilt / radius interpolation between Bezier points (Blender's KEY_LINEAR, KEY_CARDINAL, KEY_BSPLINE, KEY_CU_EASE).
typedef enum CurveInterp { CURVE_INTERP_LINEAR = 0, CURVE_INTERP_CARDINAL, CURVE_INTERP_BSPLINE, CURVE_INTERP_EASE } CurveInterp;
// Fill mode flags (Blender's CU_BACK, CU_FRONT): 3D curves: 0 Full, both Half; 2D curves: 0 None, both Both.
typedef enum CurveFillFlag { CURVE_FILL_BACK = 1, CURVE_FILL_FRONT = 2 } CurveFillFlag;
typedef enum CurveBevelMode { CURVE_BEVEL_ROUND = 0, CURVE_BEVEL_OBJECT = 1 } CurveBevelMode;
// Taper radius (Blender's taper_radius_mode): the taper replaces, multiplies or is added to the points' radius.
typedef enum CurveTaperMode { CURVE_TAPER_OVERRIDE = 0, CURVE_TAPER_MULTIPLY, CURVE_TAPER_ADD } CurveTaperMode;
// Selection of a point (Blender's f1 / f2 / f3): left handle, knot (every Poly / NURBS point), right handle.
typedef enum CurveSelect { CURVE_SEL_H1 = 1, CURVE_SEL_KNOT = 2, CURVE_SEL_H2 = 4, CURVE_SEL_ALL = 7 } CurveSelect;

typedef struct CurvePoint {
    vec3 co;            // knot / control point
    vec3 h1, h2;        // Bezier: left and right handles
    uint8_t ht1, ht2;   // Bezier: CurveHandleType of each handle
    uint8_t sel;        // CurveSelect
    bool hide;
    float w;            // NURBS weight (Blender's 4th coordinate), 1
    float tilt;         // radians
    float radius;       // 1
} CurvePoint;

typedef struct CurveSpline {
    uint8_t type;       // CurveSplineType
    bool cyclic;
    bool endpoint;      // NURBS: the curve reaches the end points (Blender's use_endpoint_u)
    bool bezier;        // NURBS: Bezier knots (use_bezier_u)
    uint8_t order;      // NURBS: 2..6 (4)
    int resolu;         // samples per segment (12)
    bool smooth;        // smooth shading of its faces
    uint16_t mat;       // material slot
    uint8_t tilt_interp, radius_interp; // CurveInterp
    CurvePoint* pts;
    int count, cap;
} CurveSpline;

typedef struct Curve {
    bool used;
    int refcount;
    CurveSpline* splines;
    int spline_count, spline_cap;
    // Shape
    bool is_3d;         // 3D (tilt, twist) or 2D (flat in its XY plane, fillable)
    int resolu;         // Preview resolution: the resolution of new splines (12)
    int resolu_ren;     // Render resolution (0: the preview's)
    int twist_mode;     // CurveTwist (Minimum)
    float twist_smooth;
    uint8_t fill;       // CurveFillFlag bits
    bool fill_caps;     // closes the ends of bevelled open splines
    // Geometry
    float offset;       // moves the curve along its normal (Blender's offset, 0)
    float extrude;      // ext1
    float bevel_depth;  // ext2
    int bevel_res;      // 4
    int bevel_mode;     // CurveBevelMode
    char bevel_object[TL_CURVE_NAME_LEN]; // a curve object whose shape is swept along this curve (Object bevel)
    char taper_object[TL_CURVE_NAME_LEN]; // a curve object whose Y over X scales the bevel along the curve
    int taper_mode;     // CurveTaperMode
    bool map_taper;     // the taper follows the start / end mapping of the bevel
    // Path animation (Blender's Path Animation panel)
    bool path;
    int path_duration;  // frames (100)
    bool path_follow, path_radius, path_stretch;
    // Edit Mode
    int active_spline, active_point; // -1: none
    uint32_t revision;  // bumped on every change (the evaluated mesh follows it)
    struct CurveEvalCache* eval_cache; // runtime: the geometry of each spline (curve_mesh_update), never copied
    struct TextData* text; // I28: the curve is a 3D text (text3d.h: its splines are built from it), NULL: a plain curve
} Curve;

void curve_reset(Curve* cu);          // an empty, used curve with Blender's defaults
void curve_free(Curve* cu);
bool curve_copy(Curve* dst, const Curve* src); // dst must be empty or freed; false without memory
void curve_changed(Curve* cu);        // after editing: handles recalculated, the evaluation follows
void spline_init(CurveSpline* sp, int type, int resolu);
CurveSpline* curve_add_spline(Curve* cu, int type); // NULL without memory
void curve_remove_spline(Curve* cu, int index);
CurvePoint* spline_add_point(CurveSpline* sp); // appended, defaults; NULL without memory
bool spline_insert_point(CurveSpline* sp, int at, const CurvePoint* p);
void spline_remove_point(CurveSpline* sp, int index);
void curve_point_default(CurvePoint* p);
const char* curve_spline_type_name(int type);   // msgid
const char* curve_handle_type_name(int type);   // msgid

// Blender's BKE_nurb_handles_calc: auto and vector handles from the neighbors, aligned handles kept in line.
void spline_handles_calc(CurveSpline* sp);
// A NURBS spline is evaluable (Blender's BKE_nurb_check_valid_u); Bezier and Poly need two points.
bool spline_valid(const CurveSpline* sp);
// Knots of a NURBS spline (Blender's calcknots): count = order + points (+ order - 1 cyclic). Returns the count.
int spline_knots(const CurveSpline* sp, float* knots, int cap);
// The evaluated points of a spline (the wire Blender draws: Bezier segments by resolu, NURBS per knot span), at most
// cap; returns how many (pts may be NULL to count). *cyclic: the last joins the first.
int spline_eval_points(const CurveSpline* sp, int resolu, vec3* pts, int cap, bool* cyclic);

// What the evaluation needs besides the curve: the bevel object's curve (with its object's X/Y scale) and the
// taper object's curve. NULL when not set or not a curve.
typedef struct CurveEvalLinks {
    const Curve* bevel;
    float bevel_scale[2];
    const Curve* taper;
} CurveEvalLinks;

// The evaluated mesh (Blender's to_mesh): wire curves give loose edges, bevelled / extruded / filled ones faces with
// the smooth flag of their spline, the material slot and Blender's UV map. out is reset first. render: the Render
// resolution. False without memory.
bool curve_to_mesh(const Curve* cu, const CurveEvalLinks* links, bool render, Mesh* out);
// The same through the curve's cache: only the splines that changed since the last call are evaluated again (in
// parallel), and when the topology stays (moving points) the vertices of target are rewritten in place
// (*in_place, mesh_update_positions); otherwise out receives the new mesh (reset first). False without memory.
bool curve_mesh_update(Curve* cu, const CurveEvalLinks* links, Mesh* target, Mesh* out, bool* in_place);
void curve_eval_cache_free(struct CurveEvalCache* c);

// The curve as text lines ("cv", "cvbev", "cvtap", then "sp" and a "p" / "q" line per point): the .tlend block and
// the object copy buffer. curve_read_text resets cu first; false on a malformed block.
bool curve_write_text(FILE* f, const Curve* cu);
bool curve_read_text(FILE* f, Curve* cu);

// Blender's Convert > Curve from a mesh: its loose edges and then its boundary edges chained into Poly splines
// (cyclic when closed). Returns the spline count.
int curve_from_mesh(Curve* cu, const Mesh* m);

// The orientation along a spline (its evaluated points with Blender's bevel list: position, tangent, normal, binormal
// and radius), for Follow Path and the edit display of normals. Returns the point count (frames may be NULL).
typedef struct CurveFrame {
    vec3 pos, tan, nor, bin;
    float radius, tilt;
} CurveFrame;
int curve_spline_frames(const Curve* cu, int spline, CurveFrame* frames, int cap);
