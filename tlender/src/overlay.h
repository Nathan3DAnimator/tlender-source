// Viewport shading, overlays and gizmos of a 3D view (Blender's View3DShading, View3DOverlay and the gizmo flags of
// the 3D View): the options and their Blender defaults, what a view draws in a given mode (overlay_visibility,
// gizmo_visibility), the shading toggles (Z pie, Shift+Z), the colors Solid shading gives objects, the selection
// outline's detection (the CPU reference of outline.frag) and the edges the wireframe threshold keeps, and the text
// form of the options in the .tlend. No GPU and no ImGui: also in the tests.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"

struct Mesh;

// Viewport shading of a 3D view (View3D.shading). The values are stored (files, older layouts): Solid 0 and
// Rendered 1 came first. The header shows them in Blender's order, VP_HEADER_ORDER.
typedef enum ViewportShading { VP_SOLID = 0, VP_RENDERED = 1, VP_WIREFRAME = 2, VP_MATERIAL = 3, VP_COUNT } ViewportShading;
extern const int VP_HEADER_ORDER[VP_COUNT]; // wireframe, solid, material preview, rendered
const char* viewport_shading_name(int shading); // msgid

// Solid shading's lighting (Blender's Studio / MatCap / Flat).
typedef enum ShadingLight { SHADING_LIGHT_STUDIO = 0, SHADING_LIGHT_MATCAP, SHADING_LIGHT_FLAT, SHADING_LIGHT_COUNT } ShadingLight;
// Solid shading's color (Blender's Material / Object / Attribute / Single / Random / Texture, and Tlender's UV Grid).
// The first three values are older (they were the only ones): Object 0, Texture 1, UV Grid 2.
typedef enum SolidColor {
    SOLID_COLOR_OBJECT = 0,
    SOLID_COLOR_TEXTURE,
    SOLID_COLOR_UV_GRID,
    SOLID_COLOR_MATERIAL,
    SOLID_COLOR_ATTRIBUTE,
    SOLID_COLOR_SINGLE,
    SOLID_COLOR_RANDOM,
    SOLID_COLOR_COUNT
} SolidColor;
extern const int SOLID_COLOR_ORDER[SOLID_COLOR_COUNT]; // Blender's order in the popover
const char* solid_color_name(int color); // msgid
// The colors that draw images on the faces (the textured buffers and pipelines).
static inline bool solid_color_textured(int c) { return c == SOLID_COLOR_TEXTURE || c == SOLID_COLOR_UV_GRID; }

typedef enum WireColor { WIRE_COLOR_THEME = 0, WIRE_COLOR_OBJECT, WIRE_COLOR_RANDOM, WIRE_COLOR_COUNT } WireColor;
typedef enum ShadingBackground { SHADING_BG_THEME = 0, SHADING_BG_WORLD, SHADING_BG_VIEWPORT, SHADING_BG_COUNT } ShadingBackground;
typedef enum CavityType { CAVITY_WORLD = 0, CAVITY_SCREEN, CAVITY_BOTH, CAVITY_COUNT } CavityType;
// How selected meshes show: the screen-space outline (Blender's), their edges (Tlender's former look) or both.
typedef enum SelectionStyle { SEL_STYLE_OUTLINE = 0, SEL_STYLE_WIRE, SEL_STYLE_BOTH, SEL_STYLE_COUNT } SelectionStyle;

// Blender's Viewport Shading popover.
typedef struct ViewShading {
    int light;               // ShadingLight
    int studio;              // studio light (studiolight.h)
    int matcap;              // MatCap (studiolight.h)
    bool matcap_flip;        // mirrored left-right
    float single_color[3];   // Single (the color itself is View3D.solid_color)
    int wire_color;          // WireColor (Wireframe shading)
    int background;          // ShadingBackground
    float background_color[3];
    bool backface_culling;
    float xray_alpha;        // X-ray of Solid shading (View3D.xray)
    bool xray_wire;          // X-ray of Wireframe shading: the faces hide no edges
    float xray_alpha_wire;   // the faces' opacity in it
    bool shadow;
    float shadow_intensity;
    float light_dir[3];      // world direction toward the shadows' light (Blender's scene light direction)
    bool cavity;
    int cavity_type;         // CavityType
    float cavity_ridge, cavity_valley;       // World (ambient occlusion in screen space)
    float curvature_ridge, curvature_valley; // Screen (curvature of the normals)
    bool outline;            // the objects' outline (black by default)
    float outline_color[3];
    bool specular;           // Studio's specular highlights
    // Material Preview: the HDRI (studiolight.h), its rotation about Z (radians), strength, the opacity and blur of
    // the world behind the objects.
    int hdri;
    float hdri_rotation, hdri_strength, hdri_opacity, hdri_blur;
    bool scene_world;        // Material Preview lit by the scene's World (Blender's Scene World) instead of the HDRI
    // Solid > Texture: what the images' alpha does (TexAlpha: Blender's Workbench drops the texels below 0.1), and the
    // material channel the faces show (MatChannel, matchannel.h: 0 the image, else Base Color, Metallic...)
    int tex_alpha;
    float tex_alpha_cutoff;
    int tex_channel;
    // Solid's Depth of Field (Blender's Workbench option, off by default): the camera's, looking through it. Material
    // Preview always shows it there, as EEVEE does (renderer_dof.c)
    bool dof;
    int rt_view;             // Rendered with the Real-Time engine: its view mode (rt_engine.h RT_VIEW_*: Nanite, Lumen, lights...)
} ViewShading;

// Solid > Texture: the images' alpha. Clip: the texels under the cutoff are not drawn (Blender's Workbench, 0.1);
// Dithered: the alpha as coverage (Material Preview's dithered transparency); None: opaque.
typedef enum TexAlpha { TEX_ALPHA_CLIP = 0, TEX_ALPHA_DITHER, TEX_ALPHA_NONE, TEX_ALPHA_COUNT } TexAlpha;

// Blender's Viewport Overlays popover (and its Mesh Edit Mode part). The floor is View3D.show_grid and the bones'
// options stay in View3D (show_bones, bones_over, fade_geometry).
typedef struct ViewOverlays {
    bool show;               // every overlay (Shift+Alt+Z)
    // Guides
    bool axis_x, axis_y, axis_z;
    bool text_info, stats, cursor;
    // Objects
    bool extras;             // cameras, lights, empties
    bool relations;          // relationship lines
    bool outline;            // outline of the selected meshes (sel_style decides with their edges)
    int sel_style;           // SelectionStyle
    bool origins, origins_all;
    // Geometry
    bool wireframe;
    float wire_threshold;    // 0..1: edges between faces flatter than this are hidden (1: every edge)
    float wire_opacity;
    bool fade_inactive;      // Edit Mode: the other objects fade toward the background
    float fade_inactive_alpha;
    bool face_orientation;   // front faces blue, back faces red
    // Mesh Edit Mode
    bool edit_faces, edit_centers, edit_seams, edit_sharp, edit_crease, edit_bevel;
    bool edit_vnormals, edit_lnormals, edit_fnormals;
    float normal_size;
    // Camera (camera.h): the focus plane and the depth of field's near / far limits of the cameras with depth of field,
    // and the composition guides, safe areas, passepartout and name while looking through a camera
    bool camera_focus, camera_dof_limits, camera_guides;
    // Not a user option: the camera's focus plane and limits without the rest of the Extras (the virtual camera's
    // monitor on the phone, playblast.c)
    bool camera_focus_only;
} ViewOverlays;

// Blender's Viewport Gizmos popover.
typedef struct ViewGizmos {
    bool show;               // every gizmo
    bool navigate;           // the navigation gizmo and its buttons
    bool tool;               // the active tool's manipulator
    bool context;            // the active object's gizmos (lights, cameras)
    bool obj_move, obj_rotate, obj_scale; // the object manipulator whatever the tool
    bool light_size, camera_lens; // drag the active light's size, the active camera's lens
    bool camera_focus;       // drag the focus plane of the camera along its axis (camera.h)
} ViewGizmos;

void shading_defaults(ViewShading* s);
void overlays_defaults(ViewOverlays* o);
void gizmos_defaults(ViewGizmos* g);

// What one view draws, from its options, the shading and the mode (overlay_visibility). Overlays off hides every
// overlay, as in Blender (the edit-mode mesh too, the bones; the shading stays).
typedef struct OverlayVis {
    bool floor, axis[3], text_info, stats, cursor;
    bool extras, relations, outline, sel_wire, origins, origins_all, bones;
    bool wireframe;          // every mesh's edges (the Wireframe overlay, or Wireframe shading)
    float wire_opacity, wire_threshold;
    bool face_orientation, fade_inactive;
    bool camera_focus, camera_dof_limits, camera_guides; // the camera's helpers (ViewOverlays)
    bool edit_mesh;          // the Edit Mode overlay of the edited mesh
    bool edit_faces, edit_centers, edit_seams, edit_sharp, edit_crease, edit_bevel;
    bool edit_vnormals, edit_lnormals, edit_fnormals;
    // Solid shading's screen-space effects (only without X-ray): the outline of every object, cavity and shadow
    bool shade_outline, cavity, shadow;
    bool depth_only_meshes;  // the meshes write depth only (Rendered: the overlays hide behind them; Wireframe
                             // without X-ray: the faces hide edges)
} OverlayVis;
// shading: ViewportShading; xray: View3D.xray (Solid's X-ray); editing: a mesh in Edit Mode.
OverlayVis overlay_visibility(const ViewOverlays* o, const ViewShading* s, bool show_grid, bool show_bones, int shading,
                              bool xray, bool editing);
// The view shows hidden faces (X-ray of Solid, or of Wireframe shading).
bool shading_xray(const ViewShading* s, int shading, bool xray);

typedef struct GizmoVis {
    bool navigate;
    int manip_kinds;         // MANIP_MOVE | MANIP_ROTATE | MANIP_SCALE flags of manip.h (0: none)
    bool light_size, camera_lens, camera_focus;
} GizmoVis;
// tool_kinds: the manipulator of the active tool (0 for Select).
GizmoVis gizmo_visibility(const ViewGizmos* g, int tool_kinds);

// Shift+Z (Blender's view3d.toggle_shading): to `type`, or back to the previous shading when already there.
void shading_toggle(int* shading, int* prev, int type);

// Random color of an object from its name (Blender's Random color: hue from a hash of the name).
void overlay_random_color(const char* name, float out[3]);

// The selection outline's detection on an object id buffer (0: background; ids of the selected objects, odd for the
// active one: id = (index + 1) * 2 + active): a pixel is on the outline when another id is within `width` pixels in
// one of the 8 directions; it takes the id of the active side if any, else the larger. out: the outline's id per
// pixel, 0 off. The GPU's outline.frag does the same.
void overlay_outline_detect(const uint32_t* ids, int w, int h, int width, uint32_t* out);
static inline uint32_t overlay_outline_id(int object, bool active) { return (uint32_t)(object + 1) * 2u + (active ? 1u : 0u); }

// Edges the wireframe threshold keeps (Blender's Wireframe slider): an edge between two faces has the sharpness
// min(1, angle / 90 degrees) of their normals and shows when it reaches 1 - threshold (so a cube's edges stay even
// at 0); boundary and non-manifold edges always. threshold >= 1 keeps every edge. Writes the kept edge indices into
// out (edge_count entries) and returns how many.
uint32_t overlay_wire_edges(const struct Mesh* m, float threshold, uint32_t* out);

// Text form of a view's options (the .tlend's "viewopts" line, without the tag): "key=value" words; unknown keys are
// skipped, missing ones keep their values. view_options_write returns the length (truncated to cap).
struct View3D;
size_t view_options_write(const struct View3D* v, char* out, size_t cap);
void view_options_parse(struct View3D* v, const char* text);

// The color Solid shading gives the faces of slot `slot` of an object (color: SolidColor; the textured ones give the
// material color, their images come from viewtex), and the material's metallic / roughness (Material and Material
// Preview; 0 / 0.5 otherwise, Blender's defaults). Attribute shows white: Tlender's meshes have no color attributes yet.
struct Scene;
struct Object;
void overlay_object_color(const struct Scene* s, const struct Object* o, int slot, int color, const ViewShading* sh,
                          float rgb[3], float* metallic, float* roughness);
// The object's faces are drawn per material slot (Material color, or Material Preview, with more than one slot).
bool overlay_object_per_slot(const struct Object* o, int color, int shading);
// A material of the object shows an image (Material Preview draws it textured).
bool overlay_object_has_image(const struct Scene* s, const struct Object* o);
