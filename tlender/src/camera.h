// The camera's settings beyond the lens (Blender 5.x's Camera data and Cycles' camera): projection (perspective,
// orthographic, panoramic), sensor and its fit, shift, clipping, depth of field and the viewport display (limits,
// passepartout, composition guides, safe areas). Pure data and math, no UI or GPU: the renderers, the viewport and
// the file formats all read the camera through camera_view_params / camera_focus_distance.
#ifndef TL_CAMERA_H
#define TL_CAMERA_H

#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

#ifndef TL_CAMERA_NAME_LEN
#define TL_CAMERA_NAME_LEN 64
#endif

// Blender's Camera.type (DNA values)
typedef enum CameraType { CAM_PERSP = 0, CAM_ORTHO = 1, CAM_PANO = 2 } CameraType;
// Blender's Camera.sensor_fit
typedef enum CameraSensorFit { CAM_FIT_AUTO = 0, CAM_FIT_HORIZONTAL = 1, CAM_FIT_VERTICAL = 2 } CameraSensorFit;
// Blender's Camera.panorama_type (DNA values): every panorama Cycles has (checked pixel by pixel against Cycles 5.1:
// tools/cam_dir_ref.py, tlender_tests blend-camera)
typedef enum CameraPano {
    CAM_PANO_EQUIRECT = 0,
    CAM_PANO_FISHEYE_EQUIDISTANT = 1,
    CAM_PANO_FISHEYE_EQUISOLID = 2,
    CAM_PANO_MIRRORBALL = 3,
    CAM_PANO_FISHEYE_POLYNOMIAL = 4,  // Fisheye Lens Polynomial: theta = -(k0 + k1 r + ... + k4 r^4), r in mm
    CAM_PANO_CUBEMAP_FACE = 5,        // Equiangular Cubemap Face
    CAM_PANO_CENTRAL_CYLINDRICAL = 6, // Central Cylindrical (Blender 4.2+)
    CAM_PANO_COUNT
} CameraPano;
// Blender's Camera.lens_unit: the field shown in the panel (the lens stays in millimeters)
typedef enum CameraLensUnit { CAM_LENS_MM = 0, CAM_LENS_FOV = 1 } CameraLensUnit;

// Composition guides (Blender's Camera.dtx bits)
enum {
    CAM_GUIDE_CENTER = 1,
    CAM_GUIDE_CENTER_DIAG = 2,
    CAM_GUIDE_THIRDS = 4,
    CAM_GUIDE_GOLDEN = 8,
    CAM_GUIDE_GOLDEN_TRI_A = 16,
    CAM_GUIDE_GOLDEN_TRI_B = 32,
    CAM_GUIDE_HARMONY_TRI_A = 64,
    CAM_GUIDE_HARMONY_TRI_B = 128,
};
// Display flags (Blender's Camera.flag bits)
enum {
    CAM_SHOW_LIMITS = 1,
    CAM_SHOW_PASSEPARTOUT = 4,
    CAM_SHOW_SAFE = 8,
    CAM_SHOW_NAME = 16,
    CAM_SHOW_SENSOR = 256,
    CAM_SHOW_SAFE_CENTER = 512,
    CAM_DNA_ANGLETOGGLE = 32, // the lens shown as a field of view (Blender's lens_unit; CameraSettings.lens_unit here)
    // Tlender's: the focus plane and the depth of field's near / far limits in the viewport
    CAM_SHOW_FOCUS_PLANE = 1 << 16,
    CAM_SHOW_DOF_LIMITS = 1 << 17,
};

typedef struct CameraSettings {
    int type;          // CameraType
    int lens_unit;     // CameraLensUnit
    int sensor_fit;    // CameraSensorFit
    int pano_type;     // CameraPano
    float sensor_w, sensor_h; // mm (36 x 24)
    float shift_x, shift_y;   // fractions of the larger side of the frame (Blender's shift)
    float clip_start, clip_end; // m (0.1, 1000)
    float ortho_scale;        // m across the fitted side (6)
    float fisheye_fov;        // radians (pi)
    float fisheye_lens;       // mm (10.5)
    float lat_min, lat_max, lon_min, lon_max; // radians: the equirectangular range
    float poly_k[5];          // Fisheye Lens Polynomial coefficients k0..k4 (Blender's defaults)
    float cyl_u_min, cyl_u_max; // Central Cylindrical: the azimuth range (radians, -pi..pi)
    float cyl_v_min, cyl_v_max; // and the height range (-1..1) on the cylinder of
    float cyl_radius;           // this radius (1)
    // Depth of field (Blender's Camera.dof)
    bool use_dof;
    char focus_object[TL_CAMERA_NAME_LEN]; // by name, "" = the distance
    char focus_bone[TL_CAMERA_NAME_LEN];   // a bone of that armature (Blender's focus_subtarget): its posed head
    float focus_distance;     // m (10)
    float fstop;              // f-number (2.8)
    int blades;               // 0 = round (fewer than 3 is round, as Cycles)
    float blade_rotation;     // radians
    float aperture_ratio;     // anamorphic: 1 = round bokeh, > 1 tall
    // Viewport display
    float display_size;       // m (1)
    uint32_t flags;           // CAM_SHOW_* (passepartout)
    uint32_t guides;          // CAM_GUIDE_*
    float passepartout_alpha; // 0.5
    float coc_mm;             // acceptable circle of confusion for the DOF limits, mm (0 = sensor diagonal / 1442)
} CameraSettings;

void camera_settings_default(CameraSettings* c);

// Sensor size used for the fit (Blender's BKE_camera_sensor_size) and whether the fit is horizontal for an image of
// the given aspect (width / height).
float camera_sensor_size(const CameraSettings* c);
bool camera_fit_horizontal(const CameraSettings* c, float aspect);
// Field of view along the fitted side from the lens (mm), and back.
float camera_fov_from_lens(float lens_mm, float sensor_mm);
float camera_lens_from_fov(float fov, float sensor_mm);

// How a camera maps the image. Perspective: a pixel at normalized device coordinates (sx, sy) in [-1, 1] (x right,
// y up) looks along (sx * half_w + off_x, sy * half_h + off_y, 1) in the camera's frame (tangents); orthographic: the
// same in meters on the image plane; panoramic: (sx * half_w + off_x, sy * half_h + off_y) are the projection's own
// coordinates (Cycles': the equirectangular angles phi and theta, the fisheye's normalized or sensor (mm) position,
// the mirror ball's disk position), off_* holding the shift.
typedef struct CameraView {
    int type, pano;           // CameraType, CameraPano
    float half_w, half_h;
    float off_x, off_y;
    float fisheye_fov, fisheye_lens;
    float poly_k[5];          // Fisheye Lens Polynomial
    float cyl_radius;         // Central Cylindrical
    float clip_start, clip_end;
} CameraView;
// lens_mm: the lens (Object.cam_lens_mm); w x h: the image.
void camera_view_params(const CameraSettings* c, float lens_mm, int w, int h, CameraView* out);
// The window of the viewport through the camera: the image's [-1, 1] maps to [x0, x1] x [y0, y1] of the camera frame
// (normalized device coordinates of the render frame). Rescales the half sizes and offsets accordingly.
void camera_view_window(CameraView* v, float x0, float y0, float x1, float y1);
// Direction (camera frame: x right, y up, z forward; unit) of the panoramic projection at its own coordinates
// (px, py); false outside the image (the fisheye's circle, the mirror ball's disk).
bool camera_pano_direction(const CameraView* v, float px, float py, vec3* dir);

// Lens radius (m) of the depth of field (Cycles': lens / (2 f-number); orthographic: 1 / (2 f-number)); 0 = pinhole.
float camera_aperture_radius(const CameraSettings* c, float lens_mm);
// The default acceptable circle of confusion (mm) for the sensor: its diagonal / 1442 (0.03 mm on 36 x 24).
float camera_coc_mm(const CameraSettings* c);
// Near and far limits (m) of the depth of field around the focus distance (the thin lens with the acceptable circle of
// confusion); far is +inf beyond the hyperfocal distance. Perspective only (orthographic: the focus +- the depth
// where the blur reaches the circle).
void camera_dof_limits(const CameraSettings* c, float lens_mm, float focus, float* near_m, float* far_m);
// Blur circle diameter (mm on the sensor) of a point at distance d (m) with the camera focused at `focus`.
float camera_blur_mm(const CameraSettings* c, float lens_mm, float focus, float d);

// Safe areas of the camera view (Blender's scene.safe_areas): margins as fractions of the frame's half size; the center
// ones for a 4:3 frame inside a wider one.
typedef struct SafeAreas {
    float title[2], action[2], title_center[2], action_center[2];
} SafeAreas;
void safe_areas_default(SafeAreas* s);

// Sensor presets (Blender's presets/camera): name, width and height (mm). The first is "Full frame".
typedef struct CameraPreset {
    const char* name;
    float w, h;
} CameraPreset;
int camera_preset_count(void);
const CameraPreset* camera_preset(int i);
int camera_preset_find(float w, float h); // -1 = custom

// Text of the settings (key=value pairs, as the .tlend line) and back; unknown keys are skipped.
void camera_settings_write(const CameraSettings* c, char* out, int cap);
void camera_settings_parse(CameraSettings* c, const char* text);

#endif
