// Compositor node types (Blender 5.x's CompositorNode*): their sockets, with Blender's names, identifiers, defaults
// and menu values, so a tree reads and writes .blend files socket by socket. The compositor trees are NodeTrees
// (nodes.h) whose nodes are these types plus a few of the shader types Blender 5.x shares with the compositor (Math,
// Mix, Color Ramp, Gamma, Map Range, Clamp, Separate / Combine XYZ, Vector Math, Value).
// Blender 5.x keeps most options in menu and boolean sockets: here they are inputs too (SOCKF_MENU / SOCKF_BOOL, the
// item's Blender enum value in in[i][0]), never linked.
#pragma once
#include <stdbool.h>

#include "nodes.h"

typedef enum CmpNodeType {
    // Input
    CMP_NODE_RLAYERS = CMP_NODE_FIRST, // Render Layers
    CMP_NODE_IMAGE,                    // Image (Node.image: the file)
    CMP_NODE_RGB,                      // Color (Node.value)
    CMP_NODE_GROUP_INPUT,              // Group Input (the scene's compositing group has no inputs: nothing)
    CMP_NODE_BOKEH_IMAGE,
    // Output
    CMP_NODE_GROUP_OUTPUT, // Group Output: the compositor's result in Blender 5.x
    CMP_NODE_COMPOSITE,    // Composite (Blender 4.x): the same, kept for old files
    CMP_NODE_VIEWER,
    CMP_NODE_FILE_OUTPUT, // File Output (Node.image: the base path, "####" the frame)
    // Color
    CMP_NODE_ALPHA_OVER,
    CMP_NODE_CURVE_RGB,
    CMP_NODE_COLOR_BALANCE,
    CMP_NODE_HUE_SAT,
    CMP_NODE_BRIGHT_CONTRAST,
    CMP_NODE_EXPOSURE,
    CMP_NODE_INVERT,
    CMP_NODE_RGB_TO_BW,
    CMP_NODE_POSTERIZE,
    CMP_NODE_SET_ALPHA,
    CMP_NODE_TONEMAP,
    // Filter
    CMP_NODE_BLUR,
    CMP_NODE_BOKEH_BLUR,
    CMP_NODE_DEFOCUS,
    CMP_NODE_GLARE,
    CMP_NODE_DENOISE,
    CMP_NODE_FILTER,
    CMP_NODE_DILATE_ERODE,
    CMP_NODE_KUWAHARA,
    CMP_NODE_PIXELATE,
    CMP_NODE_VECTOR_BLUR,
    // Keying
    CMP_NODE_KEYING,
    CMP_NODE_CHROMA_MATTE,
    // Mask
    CMP_NODE_ELLIPSE_MASK,
    CMP_NODE_BOX_MASK,
    // Transform
    CMP_NODE_TRANSFORM,
    CMP_NODE_SCALE,
    CMP_NODE_TRANSLATE,
    CMP_NODE_ROTATE,
    CMP_NODE_CROP,
    CMP_NODE_FLIP,
    CMP_NODE_LENS_DIST,
    // Utilities / converter
    CMP_NODE_SEPARATE_COLOR,
    CMP_NODE_COMBINE_COLOR,
    CMP_NODE_Z_COMBINE,
    CMP_NODE_SWITCH,
    CMP_NODE_SPLIT,
    CMP_NODE_NORMALIZE,
    // Tracking (movieclip.h; comp_tracking.c)
    CMP_NODE_MOVIECLIP,         // Movie Clip (Node.image: the clip's name)
    CMP_NODE_MOVIE_DISTORTION,  // Movie Distortion (Node.image: the clip)
    CMP_NODE_STABILIZE,         // Stabilize 2D (Node.image: the clip)
    CMP_NODE_TRACK_COMPOSITE,   // Tracking Composite (the Tlender's): the render over the footage (Node.image: the clip)
    // Rotoscoping (T2): the mask datablock rasterized (Node.image: the mask's name)
    CMP_NODE_MASK,
    // Cryptomatte (M5b, cryptomatte.h): the matte of some names of the render's ID passes (Node.image: the names)
    CMP_NODE_CRYPTOMATTE,
    CMP_NODE_END
} CmpNodeType;

#define CMP_NODE_TYPE_COUNT (CMP_NODE_END - CMP_NODE_FIRST)

// Render Layers outputs (Blender's pass names)
enum {
    CMP_RL_IMAGE,
    CMP_RL_ALPHA,
    CMP_RL_DEPTH,
    CMP_RL_NORMAL,
    CMP_RL_DIFFCOL,
    CMP_RL_NOISY,
    CMP_RL_VECTOR,
    CMP_RL_DENOISE_NORMAL,
    CMP_RL_DENOISE_ALBEDO,
    CMP_RL_AO,             // the render layers' passes (render_layers.h)
    CMP_RL_SHADOW,         // the shadow catchers' shadow (Blender's Shadow Catcher pass)
    CMP_RL_OBJECT_MATTE,   // the objects' coverage (not the catchers)
    CMP_RL_CATCHER_MATTE,  // the shadow catchers' coverage
    CMP_RL_VOLUME,         // S36: what the media seen from the camera emit and scatter (Output > Volume pass)
    CMP_RL_COUNT
};

// Blender's enum values (DNA_node_types.h) of the menus
enum { CMP_BLUR_BOX = 0, CMP_BLUR_TENT, CMP_BLUR_QUAD, CMP_BLUR_CUBIC, CMP_BLUR_CATROM, CMP_BLUR_GAUSS, CMP_BLUR_MITCH,
       CMP_BLUR_FAST_GAUSS };
enum { CMP_GLARE_SIMPLE_STAR = 0, CMP_GLARE_FOG_GLOW, CMP_GLARE_STREAKS, CMP_GLARE_GHOST, CMP_GLARE_BLOOM,
       CMP_GLARE_SUN_BEAMS, CMP_GLARE_KERNEL };
enum { CMP_GLARE_QUALITY_HIGH = 0, CMP_GLARE_QUALITY_MEDIUM, CMP_GLARE_QUALITY_LOW };
enum { CMP_FILTER_SOFT = 0, CMP_FILTER_SHARP_BOX, CMP_FILTER_LAPLACE, CMP_FILTER_SOBEL, CMP_FILTER_PREWITT,
       CMP_FILTER_KIRSCH, CMP_FILTER_SHADOW, CMP_FILTER_SHARP_DIAMOND };
enum { CMP_DILATE_STEP = 0, CMP_DILATE_THRESHOLD, CMP_DILATE_DISTANCE, CMP_DILATE_FEATHER };
enum { CMP_FALLOFF_SMOOTH = 0, CMP_FALLOFF_SPHERE, CMP_FALLOFF_ROOT, CMP_FALLOFF_SHARP, CMP_FALLOFF_LIN,
       CMP_FALLOFF_CONST, CMP_FALLOFF_INVSQUARE = 7 }; // Blender's PROP_* proportional falloffs
enum { CMP_LENS_RADIAL = 0, CMP_LENS_HORIZONTAL };
enum { CMP_SCALE_RELATIVE = 0, CMP_SCALE_ABSOLUTE, CMP_SCALE_SCENE_SIZE, CMP_SCALE_RENDER_SIZE };
enum { CMP_SCALE_STRETCH = 0, CMP_SCALE_FIT, CMP_SCALE_CROP };
enum { CMP_KUWAHARA_CLASSIC = 0, CMP_KUWAHARA_ANISOTROPIC };
enum { CMP_INTERP_NEAREST = 0, CMP_INTERP_BILINEAR, CMP_INTERP_BICUBIC, CMP_INTERP_ANISOTROPIC };
enum { CMP_EXT_CLIP = 0, CMP_EXT_EXTEND, CMP_EXT_REPEAT };
enum { CMP_SETALPHA_APPLY = 0, CMP_SETALPHA_REPLACE };
enum { CMP_ALPHAOVER_OVER = 0, CMP_ALPHAOVER_DISJOINT, CMP_ALPHAOVER_CONJOINT };
enum { CMP_BALANCE_LGG = 0, CMP_BALANCE_CDL, CMP_BALANCE_WHITEPOINT };
enum { CMP_MASK_ADD = 0, CMP_MASK_SUBTRACT, CMP_MASK_MULTIPLY, CMP_MASK_NOT };
enum { CMP_DENOISE_PREFILTER_FAST = 0, CMP_DENOISE_PREFILTER_NONE, CMP_DENOISE_PREFILTER_ACCURATE };
enum { CMP_DENOISE_QUALITY_SCENE = 0, CMP_DENOISE_QUALITY_HIGH, CMP_DENOISE_QUALITY_BALANCED, CMP_DENOISE_QUALITY_FAST };
enum { CMP_COLOR_RGB = 0, CMP_COLOR_HSV, CMP_COLOR_HSL, CMP_COLOR_YCC, CMP_COLOR_YUV };
enum { CMP_YCC_ITU601 = 0, CMP_YCC_ITU709, CMP_YCC_JFIF };
enum { CMP_TONEMAP_SIMPLE = 0, CMP_TONEMAP_PHOTORECEPTOR };
enum { CMP_MASK_SIZE_SCENE = 0, CMP_MASK_SIZE_FIXED, CMP_MASK_SIZE_FIXED_SCENE }; // Mask node's Size Source
enum { CMP_DEFOCUS_OCTAGON = 8, CMP_DEFOCUS_HEPTAGON = 7, CMP_DEFOCUS_HEXAGON = 6, CMP_DEFOCUS_PENTAGON = 5,
       CMP_DEFOCUS_SQUARE = 4, CMP_DEFOCUS_TRIANGLE = 3, CMP_DEFOCUS_CIRCLE = 0 }; // NodeDefocus.bktype

const NodeDef* cmp_node_def(int type);
const NodeDef* cmp_node_def_by_idname(const char* idname); // also the compositor's Blender 4.x idnames that became
                                                          // shared shader nodes return NULL (the importer maps them)
// The types of the compositor's Add menu, in menu order: the compositor's own and the shared shader nodes.
int cmp_node_add_list(const NodeDef** out, int cap);
// Defaults beyond the sockets' (the Color node's color, File Output's path...): node_init calls it.
void cmp_node_init_defaults(Node* n);
bool cmp_node_is_output(int type); // Group Output, Composite, Viewer, File Output
bool cmp_input_available(const Node* n, int sock); // false: the node's menus make the input unused
// A node type the compositor evaluates (its own types and the shared shader nodes).
bool cmp_node_type_supported(int type);
// The input socket by Blender identifier (socket_ident), -1.
int cmp_node_input_index(const NodeDef* d, const char* ident);
int cmp_node_output_index(const NodeDef* d, const char* ident);
// A menu socket's item index for a value, and the value of an index.
int cmp_menu_index(const SocketDef* s, int value);
int cmp_menu_value(const SocketDef* s, int index);
