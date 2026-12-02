// The scene's retopology settings (Scene.retopo, .tlend v35): the target (the high poly), the Retopology overlay, the
// projection and symmetry of the manual tools, the automatic retopology's options and its guide curves. The tools
// are retopo.h (core), app_retopo.h and ui_retopo.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

#define TL_RETOPO_NAME_LEN 64

typedef struct SceneRetopo {
    char target[TL_RETOPO_NAME_LEN]; // the object retopologized (by name, as constraint targets); "" none
    char mesh[TL_RETOPO_NAME_LEN];   // the retopo mesh drawn over it (selecting it enters Edit Mode on it); "" none
    bool overlay;      // Blender's Retopology overlay: the edited mesh over the target, see-through
    float offset;      // its distance toward the eye (world units at the object)
    float alpha;       // its faces' opacity
    bool project;      // new and moved vertices land on the target's surface (Snap to Face Project / Nearest)
    bool mirror_x;     // the manual tools keep the X = 0 plane (with a Mirror modifier with clipping)
    bool all_visible;  // the manual tools draw on every visible mesh (RetopoFlow's sources), not only the target
    // automatic retopology (autoretopo.h)
    int auto_faces;
    float auto_adaptive;
    bool auto_pure_quads;
    float auto_sharp_angle; // radians
    bool auto_detect_sharp, auto_keep_boundary, auto_use_seams, auto_use_materials;
    uint8_t auto_symmetry;  // 1 X, 2 Y, 4 Z
    float auto_curvature;
    float auto_guide_strength;
    int auto_smooth;
    // guides (ZRemesher's curves) drawn on the target: polylines in its object space
    vec3* guide_pts;
    uint32_t* guide_start; // guide g uses guide_pts[guide_start[g] .. guide_start[g + 1])
    uint32_t guide_count, pts_count, pts_cap, start_cap;
} SceneRetopo;

void scene_retopo_defaults(SceneRetopo* r);
void scene_retopo_free(SceneRetopo* r);            // the guides (and back to the defaults)
bool scene_retopo_add_guide(SceneRetopo* r, const vec3* p, uint32_t n);
void scene_retopo_remove_last_guide(SceneRetopo* r);
void scene_retopo_clear_guides(SceneRetopo* r);
// An object renamed: the target and the retopo mesh follow it.
void scene_retopo_object_renamed(SceneRetopo* r, const char* old_name, const char* new_name);
