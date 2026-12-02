// Motion blur: the scene's motion over the shutter, gathered for the render (kernel/kernel_motion.h reads it).
//
// The animation is evaluated at the shutter's positions (sub-frames): object transforms (F-curves, parents, constraints,
// drivers) and the deformations the pose makes (Armature, shape keys, modifier stacks that follow them). Simulations are
// not stepped at sub-frames (that would change their caches): an object whose transform or mesh comes from a
// simulation keeps still, unless its mesh carries a "velocity" attribute (liquids), which moves the vertices linearly.
// The scene is put back as it was (values saved and restored: an unkeyed edit on an animated object stays).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "kernel/kernel_types.h"
#include "render.h"
#include "scene.h"

#define MOT_XFORM 1  // the object's transform changes
#define MOT_DEFORM 2 // its vertices move in its own space

typedef struct RenderMotion {
    int steps;                  // positions over the interval (0: no motion data)
    bool blur;                  // the image is motion blurred (else the motion only feeds the Vector pass)
    bool rolling_only;          // R5: no blur, each sensor line at its own moment (RenderSettings.rolling_readout)
    float frames[MB_MAX_STEPS]; // scene frame of each position
    float interval;             // frames from the first position to the last
    bool cam_moves;
    RenderCamera cam[MB_MAX_STEPS];
    int nobj;
    mat4* m;          // nobj * steps: object -> world at each position
    uint8_t* kind;    // per object: MOT_* bits
    vec3** co;        // per object with MOT_DEFORM: steps * vcount[i] positions in the object's space
    uint32_t* vcount;
    // S35 (RenderSettings.mb_extra, with blur): what simulations and instancers move is blurred too. hair: the scene's
    // strands at every step (hair_render_begin at each sub-frame; NULL: no hair, or the option is off)
    bool extra;
    struct HairRender* hair; // steps of them
} RenderMotion;

// S35, the Real-Time engine's final render (it samples the shutter one image at a time): seconds from the scene's frame
// to the sub-frame being converted (0: the frame). render_scene_build then puts what moves by a velocity there
// (particles, simulated surfaces with a "velocity" attribute, the gas of volumes). Set by rt_engine.c around its sync.
extern float render_motion_subframe;

// The motion of the scene around its current frame. rmesh: the meshes the render shows (NULL entries for objects that
// show none); final: the final render (render modifier levels); cam: the scene camera's object (-1: a viewport camera,
// not moved), w, h: the image size. False only without memory.
bool render_motion_capture(Scene* s, const struct Mesh* const* rmesh, bool final, int cam, int w, int h, RenderMotion* out);
void render_motion_free(RenderMotion* mo);
// An object transform as KMO_SIZE floats: translation, rotation quaternion (w x y z, the polar decomposition's) and the
// columns of the scale / shear matrix left (M = T * R * S).
void render_motion_decompose(mat4 m, float* out);
// The shutter curve's inverse CDF (SHUTTER_TABLE_SIZE floats); false when the curve is flat (no table needed).
bool render_motion_shutter_table(const float curve[MB_CURVE_POINTS], float* table);
// The animation at sub-frames, for renderers that sample the shutter one image at a time (the Real-Time engine's final
// renders): begin saves what the animation writes, to evaluates the animation (and the deformations) at a frame, end puts
// the scene back. NULL without memory (to and end do nothing then).
typedef struct RenderMotionScrub RenderMotionScrub;
RenderMotionScrub* render_motion_scrub_begin(Scene* s);
void render_motion_scrub_to(RenderMotionScrub* m, Scene* s, float frame);
void render_motion_scrub_end(RenderMotionScrub* m, Scene* s);
// The scene frame of shutter sample u in [0, 1) (the position, the length; table: the curve's inverse CDF or NULL).
float render_motion_shutter_frame(const RenderSettings* rs, float frame, float u, const float* table);
