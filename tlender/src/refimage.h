// Reference images in the viewport, for animators and modelers (pure data, no GPU: also in the tests):
//   - a camera's background images (Blender's Camera > Background Images): seen through the camera, behind or in front
//     of the scene, with opacity, frame method (Stretch / Fit / Crop), offset, rotation, scale and flips;
//   - image empties (Blender's Add > Image > Reference / Background): a plane with the image in the world, with opacity,
//     depth (Default / Front / Back), side, and shown only in orthographic or perspective views or only axis aligned.
// Movies and image sequences follow the timeline through their ImageUser (Frames, Start, Offset, Cyclic: video_in.h);
// each user decodes its own frames (refimage_update). None of them render.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "image.h"
#include "math3d.h"
#include "movieclip.h"
#include "video_in.h"

#define TL_REF_IMAGES 3 // background images per camera (an image empty uses the first)

// Image empties: Blender's empty_image_depth; camera backgrounds: Back (0) or Front (1), its display_depth.
typedef enum RefDepth { REF_DEPTH_DEFAULT = 0, REF_DEPTH_FRONT = 1, REF_DEPTH_BACK = 2 } RefDepth;
typedef enum RefSide { REF_SIDE_DOUBLE = 0, REF_SIDE_FRONT = 1, REF_SIDE_BACK = 2 } RefSide; // empty_image_side
typedef enum RefFrameMethod { REF_FRAME_STRETCH = 0, REF_FRAME_FIT = 1, REF_FRAME_CROP = 2 } RefFrameMethod;
enum RefFlags {
    REF_SHOW = 1,          // camera: this background is on (show_background_image)
    REF_FLIP_X = 2,
    REF_FLIP_Y = 4,
    REF_HIDE_ORTHO = 8,    // empty: not in orthographic views (show_empty_image_orthographic off)
    REF_HIDE_PERSP = 16,   // empty: not in perspective views
    REF_AXIS_ALIGNED = 32, // empty: only when looking straight at it (show_empty_image_only_axis_aligned)
    REF_USE_ALPHA = 64,    // empty: alpha is the opacity (use_empty_image_alpha; off: opaque)
    REF_EXPANDED = 128,    // camera: its panel open
    REF_USED = 256,        // camera: the slot holds a background (made by Add Image)
    REF_UNDISTORT = 512,   // camera: without the lens distortion of the movie clip of that file (Blender's Render
                           // Undistorted): the footage as the scene camera (a pinhole) sees it
    REF_RENDERED = 1024,   // camera: also in the Rendered view, behind the render where only shadow catchers are
};

typedef struct RefImage {
    char path[TL_IMAGE_PATH_LEN]; // the image (of Scene.images, by path), "" for none
    ImageUser user;               // the frame it shows (movies and sequences)
    float alpha;                  // opacity: camera 0.5, empty 1 (Blender's)
    float offset[2];              // camera: in the frame's units (1 = half its longer side); empty: in image sizes (-0.5)
    float rotation;               // camera: radians
    float scale;                  // camera
    uint8_t depth;                // RefDepth (camera: 0 back, 1 front)
    uint8_t side;                 // RefSide (empty)
    uint8_t frame_method;         // RefFrameMethod (camera)
    uint16_t flags;               // RefFlags
} RefImage;

void refimage_default_camera(RefImage* r); // Blender's new background image
void refimage_default_empty(RefImage* r, bool background); // Reference / Background

// The image a reference shows now: a still's cache entry, or the user's own frame of a movie or sequence (made by
// refimage_update). key: "<object>/<slot>". NULL without an image.
const TlImage* refimage_texture(const char* object_name, int slot, const char* path);
// The frames of every reference of the scene at frame (the references that are gone are freed). wait: decoded now
// (tests); prefetch: the next frames asked for (playing). True when a shown frame changed. Pure scene data: the
// Object's references (scene.h) are passed by the caller through refimage_update_one.
void refimage_begin_update(void);
// The lens a background's frames are undistorted by (REF_UNDISTORT: its movie clip's), in the clip's pixels.
typedef struct RefLens {
    ClipCamera cam;
    float f, cx, cy;
    int w, h;
} RefLens;
// lens: NULL shows the frames as decoded; else each new frame is remapped to the pinhole (f, cx, cy) of the lens.
// max_wait (with wait): the longest the decode of a frame may hold the caller, in seconds; < 0 waits until it is done
// (renders, tests). A reference whose frame was not ready in time keeps the frame it had and counts as late.
bool refimage_update_one(const char* object_name, int slot, const char* path, int kind, const ImageUser* u, int frame,
                         bool wait, double max_wait, int prefetch, const RefLens* lens);
// The references of the last update (since refimage_begin_update) that show another frame than the one asked for.
int refimage_late_count(void);
// A 3D view drew the scene camera's backgrounds (renderer_refimage.c, each frame it does): the interface decodes and
// waits for a camera's movie only while one is on screen (refimage_camera_shown, within that many seconds).
void refimage_note_camera_shown(void);
bool refimage_camera_shown(double within);
// The remap itself (tests): RGBA8 texels (a TlImage's: bottom row first) of the lens's frame undistorted into out.
void refimage_undistort(const uint32_t* in, int w, int h, const RefLens* lens, uint32_t* out);
void refimage_end_update(void); // frees the references not updated since begin
void refimage_free_all(void);
int refimage_runtime_count(void);

// --- Geometry ---
// The image's aspect (width / height) of a texture, 1 without one.
float refimage_aspect(const TlImage* im);
// An image empty's quad in its object space: corners 0..3 = (u, v) (0, 0), (1, 0), (1, 1), (0, 1) of the image, in the XY
// plane, the longer side `size` long, from offset (Blender's: -0.5, -0.5 centers it).
void refimage_empty_quad(float size, float aspect, const float offset[2], vec3 out[4]);
// Whether an image empty shows in a view: view_dir is the direction the view looks along (world), ortho the
// projection. The plane's normal is the object's Z (world).
bool refimage_empty_visible(const RefImage* r, vec3 normal, vec3 view_dir, bool ortho);
// A camera background's quad in the camera frame's normalized space (the frame centered at 0, its half sizes
// half_w x half_h): corners 0..3 = image (u, v) (0, 0), (1, 0), (1, 1), (0, 1). Blender's
// camera_background_images_matrix_get (frame method, then scale with flips, rotation, offset).
void refimage_camera_quad(const RefImage* r, float aspect, float half_w, float half_h, float out[4][2]);
