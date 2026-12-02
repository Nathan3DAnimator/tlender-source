// The Lighting workspace's operations (light.h holds the data): the 3D view tools that place and aim lights (Gaffer's
// and Light Wrangler's highlight placement, Maya's aim), presets and rigs around the selection, false color, and the
// light mixes: the Rendered viewport's live mix of its light channels and the final render's Light Mixer.
#pragma once
#include <stdbool.h>

#include "light.h"
#include "math3d.h"

typedef struct App App;
typedef struct ViewportRender ViewportRender;

typedef enum LightTool {
    LTOOL_NONE = 0,
    LTOOL_HIGHLIGHT, // drag over a surface: the light goes where its reflection (the highlight) lands under the mouse
    LTOOL_DIFFUSE,   // drag over a surface: the light faces it along its normal
    LTOOL_AIM,       // click a point: the light (the selected lights) aim at it
    LTOOL_ORBIT,     // drag: the light turns around its target; Ctrl+drag or the wheel: nearer / farther
    LTOOL_COUNT
} LightTool;

typedef struct LightingApp {
    int tool;             // LightTool of the 3D view (the Lighting workspace's toolbar)
    // A drag of a tool: the light, what it started from (Esc puts it back) and the distance kept
    bool pressed;
    int light;
    vec3 start_loc, start_rot;
    vec3 start_target;
    bool start_has_target;
    float press_x, press_y, last_x, last_y;
    float dist;
    // Hover over a surface (the tool's preview)
    bool hover_ok;
    vec3 hover_point, hover_normal, hover_light;
    // False color (the view transform it replaced)
    bool false_color;
    int view_before;
    // Light Editor
    int tab;              // 0 lights, 1 groups and mixer, 2 linking
    char filter[64];
    int anchor;           // Shift+click range start
    // The final render's light channels (F12): the image as rendered, the channels, what they hold and the mix shown
    float* render_base;
    float* render_channels;
    size_t render_cap;
    int render_nch;
    int render_vol;       // S36: which of the render's channels is the volume AOV (after the mixer's), -1: none
    bool render_has_vol;
    LightAovMap render_aov;
    float render_k[TL_MAX_LIGHT_GROUPS][3], render_rest;
} LightingApp;

LightingApp* app_lighting(App* app); // made on first use
void app_lighting_free(App* app);

// The light the tools and the Light Editor's single edits act on: the active object if it is a light, -1.
int app_lighting_active_light(App* app);
// The 3D view's input while a Lighting tool is on (input.c calls it before the other tools); true when it took it.
bool app_lighting_input(App* app, float mx, float my, bool hover, bool keys_ok);
// The nearest surface under the mouse (visible meshes): point and shading normal (world).
bool app_lighting_surface(App* app, float mx, float my, vec3* hit, vec3* normal);

// A preset light near the selection (aimed at it), or at the 3D cursor; a rig around the selection's bounds seen from
// the scene's camera (or the view). One undo step each.
void app_lighting_add_preset(App* app, int preset);
void app_lighting_add_rig(App* app, int rig);
void app_lighting_aim_selected(App* app);    // the selected lights aim at the active object (or the 3D cursor)
void app_lighting_light_from_view(App* app); // the active light goes to the view's eye, looking where it looks
void app_lighting_toggle_false_color(App* app);
// Light linking from the selection: a new collection with the selected objects (the active light left out) becomes the
// active light's receivers (blockers = false) or blockers.
void app_lighting_link_selected(App* app, bool blockers);
// Sets the light group of the selected emitters (group + 1; 0: none).
void app_lighting_set_group(App* app, int group_plus_one);

// The Rendered viewport's light channels (app.c): after reading a pass, the channels too (less often) and the mix into
// r->color; remix when the mix changed with no new samples (true: upload again).
void app_lighting_viewport_read(App* app, ViewportRender* r, bool finished);
bool app_lighting_viewport_remix(App* app, ViewportRender* r);
// The final render's (app_render_refresh): its channels after a read, mixed into app->render_color; remix when the
// Light Mixer changed after the render finished (true: denoise and show again).
void app_lighting_render_read(App* app);
bool app_lighting_render_remix(App* app);
bool app_lighting_render_has_channels(App* app);
