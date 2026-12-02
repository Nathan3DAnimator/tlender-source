// The compositor (compositor.h, comp_nodes.h) against Blender 5.1's: every case of tools/compositor_ref.py is built here
// with the same nodes and values, evaluated over the same procedural images and compared with Blender's result
// (tests/data/compositor/ref_v501.bin). Also the cache, the domains, the tree hash and the timings
// (`tlender_tests compositor`, `tlender_tests bench-compositor`). Included by test_core.c.
#include "comp_nodes.h"
#include "compositor.h"

// --- The procedural inputs (the same formulas as compositor_ref.py) -----------------------------------------------------

static void ct_input_color(int x, int y, int w, int h, float* o) {
    double r = (x + 0.5) / w, g = (y + 0.5) / h, b = 0.5 + 0.5 * sin(0.37 * x + 0.21 * y);
    if ((x - w * 0.3) * (x - w * 0.3) + (y - h * 0.6) * (y - h * 0.6) < 6.0) r = r * 6 + 2, g = g * 6 + 2, b = b * 6 + 2;
    if ((x - w * 0.72) * (x - w * 0.72) + (y - h * 0.3) * (y - h * 0.3) < 3.0) r = 8, g = 3, b = 1;
    if (x < w * 0.25 && y < h * 0.4) r = 0.05 + 0.1 * ((double)x / w), g = 0.8, b = 0.1;
    o[0] = (float)r, o[1] = (float)g, o[2] = (float)b, o[3] = 1.0f;
}
static void ct_input_depth(int x, int y, int w, int h, float* o) {
    double d = 1.0 + 9.0 * (x + 0.5) / w + (y > h / 2 ? 2.0 : 0.0);
    o[0] = o[1] = o[2] = (float)d, o[3] = 1.0f;
}
static void ct_input_vector(int x, int y, int w, int h, float* o) {
    (void)x, (void)w, (void)h;
    o[0] = (float)(3.0 * sin(y * 0.2)), o[1] = 2.0f, o[2] = (float)(-3.0 * sin(y * 0.2)), o[3] = -2.0f;
}

typedef struct CtImages {
    int w, h;
    CompImagePixels color, depth, vector;
    float* data[3];
} CtImages;

static void ct_images_make(CtImages* im, int w, int h) {
    memset(im, 0, sizeof *im);
    im->w = w, im->h = h;
    void (*fn[3])(int, int, int, int, float*) = { ct_input_color, ct_input_depth, ct_input_vector };
    CompImagePixels* px[3] = { &im->color, &im->depth, &im->vector };
    for (int k = 0; k < 3; k++) {
        im->data[k] = malloc(sizeof(float) * 4 * (size_t)w * h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) fn[k](x, y, w, h, im->data[k] + ((size_t)y * w + x) * 4);
        px[k]->width = w, px[k]->height = h, px[k]->rgba = im->data[k], px[k]->revision = (uint64_t)(k + 1);
    }
}
static void ct_images_free(CtImages* im) {
    for (int k = 0; k < 3; k++) free(im->data[k]);
}
static const CompImagePixels* ct_image(void* user, const char* path) {
    CtImages* im = user;
    if (strcmp(path, "test:color") == 0) return &im->color;
    if (strcmp(path, "test:depth") == 0) return &im->depth;
    if (strcmp(path, "test:vector") == 0) return &im->vector;
    return NULL;
}

// --- Tree building --------------------------------------------------------------------------------------------------------

static int ct_add(NodeTree* t, int type) { return nodetree_add_node(t, type, 0, 0); }
static void ct_set(NodeTree* t, int n, const char* ident, float a, float b, float c, float d) {
    const NodeDef* def = node_def(t->nodes[n].type);
    int i = cmp_node_input_index(def, ident);
    if (i < 0) {
        printf("  [teste] %s sem a entrada %s\n", def->idname, ident);
        return;
    }
    float* v = t->nodes[n].in[i];
    v[0] = a, v[1] = b, v[2] = c, v[3] = d;
}
static void ct_setf(NodeTree* t, int n, const char* ident, float a) { ct_set(t, n, ident, a, 0, 0, 1); }
static bool ct_link(NodeTree* t, int a, const char* out_ident, int b, const char* in_ident) {
    int o = cmp_node_output_index(node_def(t->nodes[a].type), out_ident);
    int i = cmp_node_input_index(node_def(t->nodes[b].type), in_ident);
    bool ok = o >= 0 && i >= 0 && nodetree_link(t, a, o, b, i);
    if (!ok) printf("  [teste] ligação %s.%s -> %s.%s recusada\n", node_def(t->nodes[a].type)->idname, out_ident,
                    node_def(t->nodes[b].type)->idname, in_ident);
    return ok;
}

typedef struct CtCase {
    NodeTree* t;
    int img, dep, vec; // the Image nodes
} CtCase;

// node(Image) -> out: the tree's usual shape
static int ct_single(CtCase* c, int type, const char* in_ident) {
    int n = ct_add(c->t, type);
    if (in_ident) ct_link(c->t, c->img, "Image", n, in_ident);
    return n;
}
static int ct_red_of(CtCase* c, int img) { // Separate Color (RGB) -> Red
    int s = ct_add(c->t, CMP_NODE_SEPARATE_COLOR);
    ct_link(c->t, img, "Image", s, "Image");
    return s;
}
static int ct_bw(CtCase* c) {
    int bw = ct_add(c->t, CMP_NODE_RGB_TO_BW);
    ct_link(c->t, c->img, "Image", bw, "Image");
    return bw;
}

// Builds the case's tree; returns the output node and its socket identifier.
static bool ct_build(CtCase* c, const char* name, int* out_node, const char** out_ident) {
    NodeTree* t = c->t;
    int n = -1;
    const char* oi = "Image";
#define IS(s) (strcmp(name, s) == 0)
#define PFX(s) (strncmp(name, s, strlen(s)) == 0)
    if (IS("identity")) {
        n = c->img;
    } else if (IS("exposure")) {
        n = ct_single(c, CMP_NODE_EXPOSURE, "Image");
        ct_setf(t, n, "Exposure", 1.3f);
    } else if (IS("bright_contrast") || IS("bright_contrast_neg")) {
        n = ct_single(c, CMP_NODE_BRIGHT_CONTRAST, "Image");
        bool neg = IS("bright_contrast_neg");
        ct_setf(t, n, "Bright", neg ? -5.0f : 10.0f);
        ct_setf(t, n, "Contrast", neg ? -30.0f : 25.0f);
    } else if (IS("color_balance_lgg")) {
        n = ct_single(c, CMP_NODE_COLOR_BALANCE, "Image");
        ct_setf(t, n, "Base Lift", 0.1f);
        ct_set(t, n, "Color Lift", 1.0f, 0.8f, 0.9f, 1);
        ct_setf(t, n, "Base Gamma", 1.2f);
        ct_set(t, n, "Color Gamma", 0.9f, 1.0f, 1.1f, 1);
        ct_setf(t, n, "Base Gain", 0.9f);
        ct_set(t, n, "Color Gain", 1.1f, 1.0f, 0.8f, 1);
    } else if (IS("color_balance_cdl")) {
        n = ct_single(c, CMP_NODE_COLOR_BALANCE, "Image");
        ct_setf(t, n, "Type", CMP_BALANCE_CDL);
        ct_setf(t, n, "Base Offset", 0.05f);
        ct_set(t, n, "Color Offset", 0.02f, 0.0f, 0.0f, 1); // the Blender color socket clamps the -0.02 of the script to 0
        ct_setf(t, n, "Base Power", 1.1f);
        ct_set(t, n, "Color Power", 1.0f, 0.9f, 1.2f, 1);
        ct_setf(t, n, "Base Slope", 1.2f);
        ct_set(t, n, "Color Slope", 1.0f, 1.1f, 0.9f, 1);
    } else if (IS("color_balance_white")) {
        n = ct_single(c, CMP_NODE_COLOR_BALANCE, "Image");
        ct_setf(t, n, "Type", CMP_BALANCE_WHITEPOINT);
        ct_setf(t, n, "Input Temperature", 4500.0f);
        ct_setf(t, n, "Input Tint", 5.0f);
        ct_setf(t, n, "Output Temperature", 7500.0f);
        ct_setf(t, n, "Output Tint", -10.0f);
    } else if (IS("hue_sat")) {
        n = ct_single(c, CMP_NODE_HUE_SAT, "Image");
        ct_setf(t, n, "Hue", 0.62f);
        ct_setf(t, n, "Saturation", 1.4f);
        ct_setf(t, n, "Value", 0.8f);
        ct_setf(t, n, "Fac", 0.9f);
    } else if (IS("invert")) {
        n = ct_single(c, CMP_NODE_INVERT, "Color");
        ct_setf(t, n, "Fac", 0.75f);
        oi = "Color";
    } else if (IS("rgb_to_bw")) {
        n = ct_single(c, CMP_NODE_RGB_TO_BW, "Image");
        oi = "Val";
    } else if (IS("posterize")) {
        n = ct_single(c, CMP_NODE_POSTERIZE, "Image");
        ct_setf(t, n, "Steps", 5.0f);
    } else if (IS("set_alpha_apply")) {
        n = ct_single(c, CMP_NODE_SET_ALPHA, "Image");
        ct_setf(t, n, "Alpha", 0.4f);
    } else if (IS("gamma")) {
        n = ct_single(c, NODE_GAMMA, "Color");
        ct_setf(t, n, "Gamma", 1.8f);
        oi = "Color";
    } else if (PFX("mix_")) {
        static const struct {
            const char* name;
            int blend;
        } modes[] = { { "mix", BLEND_MIX }, { "add", BLEND_ADD }, { "multiply", BLEND_MUL }, { "screen", BLEND_SCREEN },
                      { "overlay", BLEND_OVERLAY }, { "difference", BLEND_DIFF }, { "darken", BLEND_DARK },
                      { "lighten", BLEND_LIGHT }, { "soft_light", BLEND_SOFT }, { "linear_light", BLEND_LINEAR },
                      { "hue", BLEND_HUE }, { "saturation", BLEND_SAT }, { "color", BLEND_COLOR }, { "value", BLEND_VAL },
                      { "dodge", BLEND_DODGE }, { "burn", BLEND_BURN }, { "divide", BLEND_DIV }, { "subtract", BLEND_SUB },
                      { "exclusion", BLEND_EXCLUSION } };
        n = ct_add(t, NODE_MIX);
        t->nodes[n].prop[0] = 2;
        for (size_t k = 0; k < sizeof modes / sizeof modes[0]; k++)
            if (strcmp(name + 4, modes[k].name) == 0) t->nodes[n].prop[1] = modes[k].blend;
        ct_setf(t, n, "Factor", 0.7f);
        ct_set(t, n, "B_Color", 0.3f, 0.6f, 0.9f, 1.0f);
        ct_link(t, c->img, "Image", n, "A_Color");
        oi = "Result_Color";
    } else if (PFX("math_")) {
        static const struct {
            const char* name;
            int op;
        } ops[] = { { "add", MATH_ADD }, { "multiply", MATH_MULTIPLY }, { "power", MATH_POWER }, { "sine", MATH_SINE },
                    { "modulo", MATH_MODULO }, { "smooth_min", MATH_SMOOTH_MIN }, { "pingpong", MATH_PINGPONG },
                    { "snap", MATH_SNAP } };
        int s = ct_red_of(c, c->img);
        n = ct_add(t, NODE_MATH);
        for (size_t k = 0; k < sizeof ops / sizeof ops[0]; k++)
            if (strcmp(name + 5, ops[k].name) == 0) t->nodes[n].prop[0] = ops[k].op;
        ct_setf(t, n, "Value_001", 0.37f);
        ct_link(t, s, "Red", n, "Value");
        oi = "Value";
    } else if (IS("color_ramp")) {
        int bw = ct_bw(c);
        n = ct_add(t, NODE_COLOR_RAMP);
        Node* nd = &t->nodes[n];
        float r[3][5] = { { 0.0f, 0.1f, 0.0f, 0.4f, 1 }, { 0.45f, 0.9f, 0.2f, 0.1f, 1 }, { 0.8f, 1.0f, 0.9f, 0.2f, 1 } };
        memcpy(nd->ramp, r, sizeof r);
        nd->ramp_count = 3;
        ct_link(t, bw, "Val", n, "Fac");
        oi = "Color";
    } else if (IS("rgb_curves")) {
        n = ct_single(c, CMP_NODE_CURVE_RGB, "Image");
        Node* nd = &t->nodes[n];
        // the default straight curves plus the points of the Python case, sorted by curve then x
        float pts[][2] = { { 0, 0 }, { 0.5f, 0.35f }, { 1, 1 } };
        int k = 0;
        for (int cv = 0; cv < 4; cv++) {
            nd->ramp[k][0] = 0, nd->ramp[k][1] = 0, nd->ramp[k][2] = (float)cv, nd->ramp[k][3] = 0, nd->ramp[k][4] = 0, k++;
            if (cv == 0) nd->ramp[k][0] = pts[1][0], nd->ramp[k][1] = pts[1][1], nd->ramp[k][2] = 0, nd->ramp[k][3] = 0, k++;
            if (cv == 2) nd->ramp[k][0] = 0.6f, nd->ramp[k][1] = 0.8f, nd->ramp[k][2] = 2, nd->ramp[k][3] = 0, k++;
            if (cv == 3) nd->ramp[k][0] = 0.3f, nd->ramp[k][1] = 0.45f, nd->ramp[k][2] = 3, nd->ramp[k][3] = 0, k++;
            nd->ramp[k][0] = 1, nd->ramp[k][1] = 1, nd->ramp[k][2] = (float)cv, nd->ramp[k][3] = 0, nd->ramp[k][4] = 0, k++;
        }
        nd->ramp_count = k;
        ct_setf(t, n, "Fac", 0.85f);
    } else if (IS("alpha_over")) {
        int sa = ct_single(c, CMP_NODE_SET_ALPHA, "Image");
        ct_setf(t, sa, "Alpha", 0.6f);
        n = ct_add(t, CMP_NODE_ALPHA_OVER);
        ct_set(t, n, "Background", 0.2f, 0.3f, 0.5f, 1.0f);
        ct_setf(t, n, "Fac", 0.9f);
        ct_link(t, sa, "Image", n, "Foreground");
    } else if (PFX("sepcomb_")) {
        static const char* modes[] = { "rgb", "hsv", "hsl", "ycc", "yuv" };
        int mode = 0;
        for (int k = 0; k < 5; k++)
            if (strcmp(name + 8, modes[k]) == 0) mode = k;
        int s = ct_add(t, CMP_NODE_SEPARATE_COLOR);
        t->nodes[s].prop[0] = mode;
        n = ct_add(t, CMP_NODE_COMBINE_COLOR);
        t->nodes[n].prop[0] = mode;
        ct_link(t, c->img, "Image", s, "Image");
        int m = ct_add(t, NODE_MATH);
        t->nodes[m].prop[0] = MATH_MULTIPLY;
        ct_setf(t, m, "Value_001", 0.7f);
        ct_link(t, s, "Green", m, "Value");
        ct_link(t, s, "Red", n, "Red");
        ct_link(t, m, "Value", n, "Green");
        ct_link(t, s, "Blue", n, "Blue");
    } else if (PFX("blur_")) {
        n = ct_single(c, CMP_NODE_BLUR, "Image");
        static const struct {
            const char* name;
            int type;
        } types[] = { { "flat", CMP_BLUR_BOX }, { "tent", CMP_BLUR_TENT }, { "quad", CMP_BLUR_QUAD }, { "cubic", CMP_BLUR_CUBIC },
                      { "gauss", CMP_BLUR_GAUSS }, { "catrom", CMP_BLUR_CATROM }, { "mitch", CMP_BLUR_MITCH } };
        ct_set(t, n, "Size", 5, 3, 0, 0);
        for (size_t k = 0; k < sizeof types / sizeof types[0]; k++)
            if (strcmp(name + 5, types[k].name) == 0) ct_setf(t, n, "Type", (float)types[k].type);
        if (IS("blur_gauss_2d")) {
            ct_set(t, n, "Size", 4, 4, 0, 0);
            ct_setf(t, n, "Type", CMP_BLUR_CUBIC);
            ct_setf(t, n, "Separable", 0);
        } else if (IS("blur_fast_gauss")) {
            ct_set(t, n, "Size", 14, 11, 0, 0);
            ct_setf(t, n, "Type", CMP_BLUR_FAST_GAUSS);
        } else if (IS("blur_extend")) {
            ct_set(t, n, "Size", 4, 4, 0, 0);
            ct_setf(t, n, "Extend Bounds", 1);
        }
    } else if (PFX("filter_")) {
        static const struct {
            const char* name;
            int type;
        } types[] = { { "soften", CMP_FILTER_SOFT }, { "box_sharpen", CMP_FILTER_SHARP_BOX }, { "diamond_sharpen", CMP_FILTER_SHARP_DIAMOND },
                      { "laplace", CMP_FILTER_LAPLACE }, { "sobel", CMP_FILTER_SOBEL }, { "prewitt", CMP_FILTER_PREWITT },
                      { "kirsch", CMP_FILTER_KIRSCH }, { "shadow", CMP_FILTER_SHADOW } };
        n = ct_single(c, CMP_NODE_FILTER, "Image");
        for (size_t k = 0; k < sizeof types / sizeof types[0]; k++)
            if (strcmp(name + 7, types[k].name) == 0) ct_setf(t, n, "Type", (float)types[k].type);
        ct_setf(t, n, "Fac", 0.8f);
    } else if (PFX("dilate_") || PFX("erode_")) {
        int bw = ct_bw(c);
        n = ct_add(t, CMP_NODE_DILATE_ERODE);
        int type = strstr(name, "step") ? CMP_DILATE_STEP : strstr(name, "distance") ? CMP_DILATE_DISTANCE : CMP_DILATE_FEATHER;
        int size = IS("dilate_step") ? 2 : IS("erode_step") ? -3 : IS("dilate_distance") ? 3 : IS("erode_distance") ? -2
                 : IS("dilate_feather") ? 4 : -3;
        ct_setf(t, n, "Type", (float)type);
        ct_setf(t, n, "Size", (float)size);
        ct_link(t, bw, "Val", n, "Mask");
        oi = "Mask";
    } else if (IS("pixelate")) {
        n = ct_single(c, CMP_NODE_PIXELATE, "Color");
        ct_setf(t, n, "Size", 5);
        oi = "Color";
    } else if (PFX("kuwahara_")) {
        n = ct_single(c, CMP_NODE_KUWAHARA, "Image");
        if (IS("kuwahara_aniso")) {
            ct_setf(t, n, "Type", CMP_KUWAHARA_ANISOTROPIC);
            ct_setf(t, n, "Size", 4);
            ct_setf(t, n, "Uniformity", 2);
        } else {
            ct_setf(t, n, "Type", CMP_KUWAHARA_CLASSIC);
            ct_setf(t, n, "Size", IS("kuwahara_classic") ? 4.0f : 7.0f);
        }
    } else if (IS("bokeh_image") || IS("bokeh_blur")) {
        int b = ct_add(t, CMP_NODE_BOKEH_IMAGE);
        ct_setf(t, b, "Flaps", 6);
        ct_setf(t, b, "Angle", 0.3f);
        ct_setf(t, b, "Roundness", 0.2f);
        ct_setf(t, b, "Catadioptric Size", 0.25f);
        ct_setf(t, b, "Color Shift", 0.3f);
        if (IS("bokeh_image")) {
            n = b;
        } else {
            n = ct_single(c, CMP_NODE_BOKEH_BLUR, "Image");
            ct_setf(t, n, "Size", 4);
            ct_link(t, b, "Image", n, "Bokeh");
        }
    } else if (PFX("glare_")) {
        n = ct_single(c, CMP_NODE_GLARE, "Image");
        ct_setf(t, n, "Quality", CMP_GLARE_QUALITY_HIGH);
        ct_setf(t, n, "Highlights Threshold", 1.5f);
        if (IS("glare_bloom")) {
            ct_setf(t, n, "Type", CMP_GLARE_BLOOM);
            ct_setf(t, n, "Size", 0.6f);
            ct_setf(t, n, "Strength", 0.8f);
        } else if (IS("glare_fog_glow")) {
            ct_setf(t, n, "Type", CMP_GLARE_FOG_GLOW);
            ct_setf(t, n, "Size", 0.5f);
        } else if (IS("glare_streaks")) {
            ct_setf(t, n, "Type", CMP_GLARE_STREAKS);
            ct_setf(t, n, "Streaks", 3);
            ct_setf(t, n, "Streaks Angle", 0.2f);
        } else if (IS("glare_ghosts")) {
            ct_setf(t, n, "Type", CMP_GLARE_GHOST);
        } else if (IS("glare_simple_star")) {
            ct_setf(t, n, "Type", CMP_GLARE_SIMPLE_STAR);
        } else if (IS("glare_simple_star_axis")) {
            ct_setf(t, n, "Type", CMP_GLARE_SIMPLE_STAR);
            ct_setf(t, n, "Diagonal Star", 0);
        } else if (IS("glare_medium")) {
            ct_setf(t, n, "Type", CMP_GLARE_STREAKS);
            ct_setf(t, n, "Quality", CMP_GLARE_QUALITY_MEDIUM);
            ct_setf(t, n, "Highlights Threshold", 1.0f);
            ct_setf(t, n, "Highlights Smoothness", 0.3f);
            ct_setf(t, n, "Clamp Highlights", 1);
            ct_setf(t, n, "Maximum Highlights", 3.0f);
            ct_setf(t, n, "Saturation", 0.6f);
            ct_set(t, n, "Tint", 1.0f, 0.7f, 0.5f, 1);
        }
    } else if (IS("defocus_scale") || IS("defocus_depth")) {
        int s = ct_red_of(c, c->dep);
        n = ct_single(c, CMP_NODE_DEFOCUS, "Image");
        ct_setf(t, n, "bokeh", CMP_DEFOCUS_HEXAGON);
        ct_setf(t, n, "angle", 0.2f);
        ct_setf(t, n, "f_stop", 2.0f);
        ct_setf(t, n, "blur_max", 6.0f);
        ct_setf(t, n, "use_zbuffer", IS("defocus_depth") ? 1.0f : 0.0f);
        ct_setf(t, n, "z_scale", 0.4f);
        ct_link(t, s, "Red", n, "Z");
    } else if (PFX("lens_")) {
        n = ct_single(c, CMP_NODE_LENS_DIST, "Image");
        if (IS("lens_radial")) {
            ct_setf(t, n, "Distortion", 0.3f);
            ct_setf(t, n, "Dispersion", 0.2f);
        } else if (IS("lens_radial_fit")) {
            ct_setf(t, n, "Distortion", -0.4f);
            ct_setf(t, n, "Dispersion", 0.1f);
            ct_setf(t, n, "Fit", 1);
        } else {
            ct_setf(t, n, "Type", CMP_LENS_HORIZONTAL);
            ct_setf(t, n, "Dispersion", 0.5f);
        }
    } else if (PFX("ellipse_") || PFX("box_")) {
        bool ellipse = PFX("ellipse_");
        const char* op = name + (ellipse ? 8 : 4);
        int bw = ct_bw(c);
        n = ct_add(t, ellipse ? CMP_NODE_ELLIPSE_MASK : CMP_NODE_BOX_MASK);
        ct_setf(t, n, "Operation", strcmp(op, "subtract") == 0 ? 1.0f : strcmp(op, "multiply") == 0 ? 2.0f : strcmp(op, "not") == 0 ? 3.0f : 0.0f);
        ct_set(t, n, "Position", 0.4f, 0.55f, 0, 0);
        ct_set(t, n, "Size", 0.5f, 0.3f, 0, 0);
        ct_setf(t, n, "Rotation", 0.4f);
        ct_setf(t, n, "Value", 0.8f);
        ct_link(t, bw, "Val", n, "Mask");
        oi = "Mask";
    } else if (IS("transform") || IS("transform_nearest") || IS("transform_bicubic_repeat")) {
        n = ct_single(c, CMP_NODE_TRANSFORM, "Image");
        if (IS("transform")) {
            ct_setf(t, n, "X", 5), ct_setf(t, n, "Y", -3), ct_setf(t, n, "Angle", 0.3f), ct_setf(t, n, "Scale", 0.8f);
        } else if (IS("transform_nearest")) {
            ct_setf(t, n, "X", 2.5f), ct_setf(t, n, "Angle", -0.5f), ct_setf(t, n, "Scale", 1.3f);
            ct_setf(t, n, "Interpolation", CMP_INTERP_NEAREST);
        } else {
            ct_setf(t, n, "X", 7), ct_setf(t, n, "Y", 4), ct_setf(t, n, "Angle", 0.1f);
            ct_setf(t, n, "Interpolation", CMP_INTERP_BICUBIC);
            ct_setf(t, n, "Extension X", CMP_EXT_REPEAT), ct_setf(t, n, "Extension Y", CMP_EXT_EXTEND);
        }
    } else if (IS("scale_relative")) {
        n = ct_single(c, CMP_NODE_SCALE, "Image");
        ct_setf(t, n, "X", 0.6f), ct_setf(t, n, "Y", 0.75f);
    } else if (IS("translate")) {
        n = ct_single(c, CMP_NODE_TRANSLATE, "Image");
        ct_setf(t, n, "X", 6.0f), ct_setf(t, n, "Y", -4.5f);
    } else if (IS("rotate")) {
        n = ct_single(c, CMP_NODE_ROTATE, "Image");
        ct_setf(t, n, "Angle", 0.7f);
    } else if (IS("crop") || IS("crop_alpha")) {
        n = ct_single(c, CMP_NODE_CROP, "Image");
        ct_setf(t, n, "X", 5), ct_setf(t, n, "Y", 4), ct_setf(t, n, "Width", 30), ct_setf(t, n, "Height", 20);
        ct_setf(t, n, "Alpha Crop", IS("crop_alpha") ? 1.0f : 0.0f);
    } else if (IS("flip")) {
        n = ct_single(c, CMP_NODE_FLIP, "Image");
        ct_setf(t, n, "Flip X", 1), ct_setf(t, n, "Flip Y", 1);
    } else if (IS("chroma_key")) {
        n = ct_single(c, CMP_NODE_CHROMA_MATTE, "Image");
        ct_set(t, n, "Key Color", 0.1f, 0.8f, 0.1f, 1);
    } else if (IS("keying") || IS("keying_post")) {
        n = ct_single(c, CMP_NODE_KEYING, "Image");
        ct_set(t, n, "Key Color", 0.1f, 0.8f, 0.1f, 1);
        if (IS("keying_post")) {
            ct_setf(t, n, "Preprocess Blur Size", 2), ct_setf(t, n, "Black Level", 0.1f), ct_setf(t, n, "White Level", 0.9f);
            ct_setf(t, n, "Postprocess Blur Size", 2), ct_setf(t, n, "Postprocess Dilate Size", 1);
            ct_setf(t, n, "Postprocess Feather Size", 2);
        }
    } else if (IS("zcombine")) {
        int s = ct_red_of(c, c->dep);
        n = ct_add(t, CMP_NODE_Z_COMBINE);
        ct_set(t, n, "B", 0.9f, 0.2f, 0.1f, 1);
        ct_setf(t, n, "Depth B", 5);
        ct_setf(t, n, "Anti-Alias", 0);
        ct_link(t, c->img, "Image", n, "A");
        ct_link(t, s, "Red", n, "Depth A");
        oi = "Result";
    } else if (IS("tonemap_simple")) {
        n = ct_single(c, CMP_NODE_TONEMAP, "Image");
        ct_setf(t, n, "Type", CMP_TONEMAP_SIMPLE), ct_setf(t, n, "Key", 0.25f), ct_setf(t, n, "Gamma", 1.2f);
    } else if (IS("tonemap_photoreceptor")) {
        n = ct_single(c, CMP_NODE_TONEMAP, "Image");
        ct_setf(t, n, "Type", CMP_TONEMAP_PHOTORECEPTOR), ct_setf(t, n, "Intensity", 0.5f);
        ct_setf(t, n, "Light Adaptation", 0.4f), ct_setf(t, n, "Chromatic Adaptation", 0.3f);
    } else if (IS("normalize")) {
        int s = ct_red_of(c, c->dep);
        n = ct_add(t, CMP_NODE_NORMALIZE);
        ct_link(t, s, "Red", n, "Value");
        oi = "Value";
    } else if (IS("split")) {
        n = ct_add(t, CMP_NODE_SPLIT);
        ct_set(t, n, "Position", 0.4f, 0.6f, 0, 0);
        ct_setf(t, n, "Rotation", 0.5f);
        ct_set(t, n, "Image_001", 0.2f, 0.4f, 0.8f, 1);
        ct_link(t, c->img, "Image", n, "Image");
    } else if (IS("vector_blur")) {
        int s = ct_red_of(c, c->dep);
        n = ct_single(c, CMP_NODE_VECTOR_BLUR, "Image");
        ct_setf(t, n, "Samples", 16), ct_setf(t, n, "Shutter", 0.8f);
        ct_link(t, c->vec, "Image", n, "Speed");
        ct_link(t, s, "Red", n, "Z");
    }
#undef IS
#undef PFX
    if (n < 0) return false;
    *out_node = n;
    *out_ident = oi;
    return true;
}

// Tolerance of each case (mean / maximum absolute difference per channel): exact algorithms get tight bounds; the ones
// that differ on purpose (SMAA, Van Vliet...) or approximate get wider ones, with the reason.
typedef struct CtTol {
    const char* prefix;
    float mean, max;
} CtTol;
static const CtTol CT_TOL[] = {
    { "glare_fog_glow", 0.01f, 0.08f },    // FFT in floats of another size order
    { "vector_blur", 0.25f, 4.0f },        // Blender's tile-based motion blur: approximated
    { "kuwahara_aniso", 0.01f, 0.5f },
    { "keying_post", 0.02f, 0.6f },
    { "glare_", 0.003f, 0.08f },
    { "defocus", 0.01f, 0.5f },
    { "lens_", 0.01f, 0.5f },
    { "transform", 0.004f, 0.5f },         // bicubic / nearest at the borders
    { "rotate", 0.004f, 0.5f },
    { "scale_", 0.004f, 0.5f },
    { "dilate_feather", 0.005f, 0.1f },
    { "erode_feather", 0.005f, 0.1f },
    { "", 1e-3f, 0.02f },
};

static void ct_tol(const char* name, float* mean, float* max) {
    for (size_t k = 0; k < sizeof CT_TOL / sizeof CT_TOL[0]; k++)
        if (strncmp(name, CT_TOL[k].prefix, strlen(CT_TOL[k].prefix)) == 0) {
            *mean = CT_TOL[k].mean, *max = CT_TOL[k].max;
            return;
        }
}

static void ct_path(char* out, size_t cap, const char* rel) { snprintf(out, cap, "%s/tests/data/compositor/%s", TLENDER_SOURCE_DIR, rel); }

static void test_compositor_blender(void) {
    printf("compositor: os nodes contra o compositor do Blender 5.1\n");
    char path[1024];
    ct_path(path, sizeof path, "ref_v501.bin");
    FILE* f = fopen(path, "rb");
    CHECK(f != NULL, "abre %s", path);
    if (!f) return;
    char magic[4];
    uint32_t count = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "TLCR", 4) != 0 || fread(&count, 4, 1, f) != 1) {
        CHECK(false, "cabeçalho da referência");
        fclose(f);
        return;
    }
    const char* only = getenv("TLENDER_COMP_ONLY");
    bool verbose = getenv("TLENDER_COMP_VERBOSE") != NULL;
    Compositor* comp = comp_create();
    int passed = 0, total = 0;
    for (uint32_t r = 0; r < count; r++) {
        char name[64];
        uint32_t wh[2];
        if (fread(name, 1, 64, f) != 64 || fread(wh, 4, 2, f) != 2) break;
        name[63] = '\0';
        size_t nf = (size_t)wh[0] * wh[1] * 4;
        float* ref = malloc(sizeof(float) * nf);
        if (!ref || fread(ref, sizeof(float), nf, f) != nf) {
            free(ref);
            break;
        }
        if (only && !strstr(name, only)) {
            free(ref);
            continue;
        }
        int w = (int)wh[0], h = (int)wh[1];
        CtImages im;
        ct_images_make(&im, w, h);
        static NodeTree t;
        nodetree_init(&t);
        CtCase c = { &t, -1, -1, -1 };
        c.img = ct_add(&t, CMP_NODE_IMAGE);
        snprintf(t.nodes[c.img].image, sizeof t.nodes[c.img].image, "test:color");
        c.dep = ct_add(&t, CMP_NODE_IMAGE);
        snprintf(t.nodes[c.dep].image, sizeof t.nodes[c.dep].image, "test:depth");
        c.vec = ct_add(&t, CMP_NODE_IMAGE);
        snprintf(t.nodes[c.vec].image, sizeof t.nodes[c.vec].image, "test:vector");
        int go = ct_add(&t, CMP_NODE_GROUP_OUTPUT);
        int on = -1;
        const char* oi = NULL;
        total++;
        if (!ct_build(&c, name, &on, &oi) || !ct_link(&t, on, oi, go, "Image")) {
            CHECK(false, "%s: árvore montada", name);
            ct_images_free(&im);
            free(ref);
            continue;
        }
        CompInput in;
        memset(&in, 0, sizeof in);
        in.render_w = w, in.render_h = h;
        in.image = ct_image, in.image_user = &im;
        CompImage res = { 0 };
        char err[160];
        bool ok = comp_evaluate(comp, &t, &in, &res, NULL, err, sizeof err) && res.rgba && res.width == w && res.height == h;
        double sum = 0.0, mx = 0.0;
        int mx_at = 0;
        if (ok)
            for (size_t i = 0; i < nf; i++) {
                double d = fabs((double)res.rgba[i] - (double)ref[i]);
                if (!(d == d)) d = 1e9;
                sum += d;
                if (d > mx) mx = d, mx_at = (int)i;
            }
        float tmean = 0, tmax = 0;
        ct_tol(name, &tmean, &tmax);
        double mean = sum / (double)nf;
        bool good = ok && mean <= tmean && mx <= tmax;
        passed += good;
        CHECK(good, "%s: média %.5f (até %.4f), máx. %.4f (até %.3f) em (%d, %d) canal %d", name, mean, tmean, mx, tmax,
              (mx_at / 4) % w, (mx_at / 4) / w, mx_at % 4);
        if (verbose && ok) {
            int p = mx_at / 4;
            printf("    tlender %.5f %.5f %.5f %.5f  blender %.5f %.5f %.5f %.5f\n", res.rgba[p * 4], res.rgba[p * 4 + 1],
                   res.rgba[p * 4 + 2], res.rgba[p * 4 + 3], ref[p * 4], ref[p * 4 + 1], ref[p * 4 + 2], ref[p * 4 + 3]);
        }
        free(res.rgba);
        ct_images_free(&im);
        free(ref);
    }
    fclose(f);
    comp_free(comp);
    printf("  %d de %d casos iguais ao Blender\n", passed, total);
}

// --- .blend: the compositing tree of a file of each Blender (tools/compositor_blend_ref.py) --------------------------------

static int ct_find_type(const NodeTree* t, int type) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static int ct_in(const NodeTree* t, int n, const char* ident) {
    if (n < 0) return -1;
    const NodeDef* d = node_def(t->nodes[n].type);
    for (int i = 0; i < d->nin; i++)
        if (strcmp(socket_ident(&d->in[i]), ident) == 0) return i;
    return -1;
}

static void test_compositor_blend_file(const char* tag) {
    char path[1024], txt[1024];
    char name[64];
    snprintf(name, sizeof name, "comp_%s.blend", tag);
    ct_path(path, sizeof path, name);
    snprintf(name, sizeof name, "comp_%s.txt", tag);
    ct_path(txt, sizeof txt, name);
    static Scene s;
    scene_init_empty(&s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    BlendImport imp;
    char err[256] = "";
    bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
    CHECK(ok, "%s: importa (%s)", tag, err);
    if (!ok) {
        scene_clear(&s);
        return;
    }
    const NodeTree* t = s.comp_tree;
    CHECK(t != NULL, "%s: a árvore de composição veio", tag);
    FILE* f = fopen(txt, "r");
    CHECK(f != NULL, "abre %s", txt);
    if (!t || !f) {
        if (f) fclose(f);
        blend_import_free(&imp);
        scene_clear(&s);
        return;
    }
    // Every node by its idname (one of each type in the file), its input values by identifier, the links
    char line[512];
    int node = -1, values = 0, wrong = 0, nodes = 0, links = 0, links_ok = 0;
    bool v5 = false;
    while (fgets(line, sizeof line, f)) {
        char a[128], b[128], c2[128], d2[128];
        int major = 0, minor = 0, use = 0;
        if (sscanf(line, "version %d %d", &major, &minor) == 2) v5 = major >= 5;
        else if (sscanf(line, "use_compositing %d", &use) == 1) CHECK(s.use_compositing == (use != 0), "%s: Composição", tag);
        else if (strncmp(line, "node ", 5) == 0 && sscanf(line, "node %127s", a) == 1) {
            nodes++;
            const NodeDef* d = node_def_by_idname(a);
            if (!d && strcmp(a, "CompositorNodeMath") == 0) d = node_def(NODE_MATH);
            node = d ? ct_find_type(t, d->type) : -1;
            CHECK(node >= 0, "%s: node %s", tag, a);
        } else if (node >= 0 && strncmp(line, "in ", 3) == 0) {
            // "in <identifier with spaces> <values>": the values are the trailing numbers
            float v[4];
            int nv = 0;
            char* p = line + strlen(line);
            while (p > line && (p[-1] == '\n' || p[-1] == '\r')) *--p = '\0';
            for (;;) {
                char* sp = strrchr(line + 3, ' ');
                if (!sp || nv >= 4) break;
                char* end;
                float x = strtof(sp + 1, &end);
                if (end == sp + 1 || *end) break;
                memmove(v + 1, v, sizeof(float) * (size_t)nv);
                v[0] = x;
                nv++;
                *sp = '\0';
            }
            int k = ct_in(t, node, line + 3);
            if (k < 0 || !nv) continue;
            const SocketDef* sd = &node_def(t->nodes[node].type)->in[k];
            if (!socket_linkable(sd) || nodetree_input_link(t, node, k) >= 0) continue;
            values++;
            int cmpn = sd->type == SOCK_FLOAT ? 1 : nv;
            for (int j = 0; j < cmpn && j < 4; j++)
                if (fabsf(t->nodes[node].in[k][j] - v[j]) > 1e-4f) {
                    wrong++;
                    CHECK(false, "%s: %s.%s[%d] = %g (Blender %g)", tag, node_def(t->nodes[node].type)->idname, line + 3, j,
                          t->nodes[node].in[k][j], v[j]);
                }
        } else if (strncmp(line, "link ", 5) == 0 && sscanf(line, "link %127s", a) == 1) {
            links++;
            (void)b, (void)c2, (void)d2;
        }
    }
    fclose(f);
    CHECK(t->node_count == nodes, "%s: %d nodes (Blender %d)", tag, t->node_count, nodes);
    links_ok = t->link_count;
    CHECK(links_ok == links, "%s: %d ligações (Blender %d)", tag, links_ok, links);
    CHECK(values > (v5 ? 30 : 5) && !wrong, "%s: %d valores de entrada iguais", tag, values);
    // Menus and settings (5.x: sockets; Defocus and the curves: the node's data in every version)
    int df = ct_find_type(t, CMP_NODE_DEFOCUS);
    if (df >= 0) {
        const Node* n = &t->nodes[df];
        CHECK(n->in[ct_in(t, df, "bokeh")][0] == 6.0f && n->in[ct_in(t, df, "f_stop")][0] == 4.0f &&
                  n->in[ct_in(t, df, "blur_max")][0] == 24.0f && n->in[ct_in(t, df, "use_zbuffer")][0] == 1.0f &&
                  n->in[ct_in(t, df, "z_scale")][0] == 2.0f,
              "%s: ajustes do Desfoque de lente", tag);
    }
    int cu = ct_find_type(t, CMP_NODE_CURVE_RGB);
    bool point = false;
    if (cu >= 0)
        for (int k = 0; k < t->nodes[cu].ramp_count; k++)
            point |= t->nodes[cu].ramp[k][2] == 3.0f && fabsf(t->nodes[cu].ramp[k][0] - 0.4f) < 1e-4f &&
                     fabsf(t->nodes[cu].ramp[k][1] - 0.55f) < 1e-4f;
    CHECK(point, "%s: o ponto da curva combinada", tag);
    int mt = ct_find_type(t, NODE_MATH);
    CHECK(mt >= 0 && t->nodes[mt].prop[0] == MATH_MULTIPLY, "%s: Matemática multiplicar", tag);
    if (v5) {
        int g = ct_find_type(t, CMP_NODE_GLARE), cb = ct_find_type(t, CMP_NODE_COLOR_BALANCE),
            bl = ct_find_type(t, CMP_NODE_BLUR), ld = ct_find_type(t, CMP_NODE_LENS_DIST);
        CHECK(g >= 0 && t->nodes[g].in[ct_in(t, g, "Type")][0] == CMP_GLARE_BLOOM, "%s: Brilho Bloom", tag);
        CHECK(cb >= 0 && t->nodes[cb].in[ct_in(t, cb, "Type")][0] == CMP_BALANCE_CDL, "%s: Balanço de cor ASC-CDL", tag);
        CHECK(bl >= 0 && t->nodes[bl].in[ct_in(t, bl, "Type")][0] == CMP_BLUR_CUBIC, "%s: Desfoque cúbico", tag);
        CHECK(ld >= 0 && t->nodes[ld].in[ct_in(t, ld, "Type")][0] == CMP_LENS_HORIZONTAL, "%s: Distorção horizontal", tag);
        CHECK(ct_find_type(t, CMP_NODE_GROUP_OUTPUT) >= 0, "%s: Saída do grupo", tag);
    } else {
        CHECK(ct_find_type(t, CMP_NODE_COMPOSITE) >= 0, "%s: Composto", tag);
    }
    // The tree evaluates (Render Layers without a render: its defaults)
    Compositor* comp = comp_create();
    CompInput in;
    memset(&in, 0, sizeof in);
    in.render_w = 64, in.render_h = 48;
    CompImage out, view;
    memset(&out, 0, sizeof out);
    memset(&view, 0, sizeof view);
    char cerr[256] = "";
    CHECK(comp_evaluate(comp, t, &in, &out, &view, cerr, sizeof cerr) && out.rgba, "%s: avalia (%s)", tag, cerr);
    free(out.rgba), free(view.rgba);
    comp_free(comp);
    blend_import_free(&imp);
    scene_clear(&s);
}

static void test_compositor_blend(void) {
    printf("compositor: árvore de composição dos .blend do Blender 4.2 a 5.1\n");
    test_compositor_blend_file("v420");
    test_compositor_blend_file("v450");
    test_compositor_blend_file("v500");
    test_compositor_blend_file("v510");
}

// --- .tlend: the tree and the Compositing option go and come back ----------------------------------------------------------

static void test_compositor_tlend(void) {
    printf("compositor: .tlend v57\n");
    static Scene s;
    scene_init_empty(&s);
    s.comp_tree = malloc(sizeof *s.comp_tree);
    comp_tree_default(s.comp_tree);
    NodeTree* t = s.comp_tree;
    int g = nodetree_add_node(t, CMP_NODE_GLARE, 100, 50);
    t->nodes[g].in[1][0] = CMP_GLARE_FOG_GLOW;
    int im = nodetree_add_node(t, CMP_NODE_IMAGE, -200, 200);
    snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", "C:/x/y.png");
    int fo = nodetree_add_node(t, CMP_NODE_FILE_OUTPUT, 400, 200);
    snprintf(t->nodes[fo].image, sizeof t->nodes[fo].image, "%s", "//out/frame_####");
    nodetree_link(t, im, 0, g, 0);
    nodetree_link(t, g, 0, fo, 0);
    s.use_compositing = false;
    char path[1024];
    snprintf(path, sizeof path, "%s/tlender_test_comp.tlend", getenv("TEMP") ? getenv("TEMP") : ".");
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    CHECK(ok, "grava (%s)", err);
    static Scene r;
    ok = ok && scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok, "lê (%s)", err);
    if (ok) {
        CHECK(!r.use_compositing, "Composição desligada volta");
        CHECK(r.comp_tree && r.comp_tree->node_count == t->node_count && r.comp_tree->link_count == t->link_count,
              "nodes e ligações");
        CHECK(r.comp_tree && comp_tree_hash(r.comp_tree) == comp_tree_hash(t), "a mesma árvore (hash)");
        CHECK(r.comp_tree && strcmp(r.comp_tree->nodes[fo].image, "//out/frame_####") == 0 &&
                  strcmp(r.comp_tree->nodes[im].image, "C:/x/y.png") == 0,
              "caminhos da Imagem e da Saída de arquivo");
        scene_clear(&r);
    }
    remove(path);
    scene_clear(&s);
}

// --- Speed: the post render stack of the brief at 1080p and 4K ------------------------------------------------------------

static double ct_bench_one(Compositor* comp, const NodeTree* t, CompInput* in, bool warm) {
    CompImage out, view;
    memset(&out, 0, sizeof out), memset(&view, 0, sizeof view);
    char err[128];
    if (!warm) comp_clear_cache(comp);
    double t0 = tl_time_seconds();
    comp_evaluate(comp, t, in, &out, &view, err, sizeof err);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    free(out.rgba), free(view.rgba);
    return ms;
}

static void test_compositor_bench(void) {
    int sizes[2][2] = { { 1920, 1080 }, { 3840, 2160 } };
    for (int z = 0; z < 2; z++) {
        int w = sizes[z][0], h = sizes[z][1];
        size_t np = (size_t)w * h;
        float* color = malloc(sizeof(float) * 4 * np);
        float* depth = malloc(sizeof(float) * np);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                ct_input_color(x % 96, y % 64, 96, 64, color + ((size_t)y * w + x) * 4);
                depth[(size_t)y * w + x] = 1.0f + 9.0f * (float)x / (float)w;
            }
        CompPasses ps;
        memset(&ps, 0, sizeof ps);
        ps.width = w, ps.height = h, ps.combined = color, ps.depth = depth, ps.revision = 1;
        CompInput in;
        memset(&in, 0, sizeof in);
        in.passes = &ps, in.render_w = w, in.render_h = h, in.camera_lens_mm = 50, in.camera_sensor_mm = 36;
        static const struct { const char* name; int type; } stages[] = {
            { "Brilho (Bloom)", CMP_NODE_GLARE }, { "Balanço de cor", CMP_NODE_COLOR_BALANCE },
            { "Desfoque gaussiano", CMP_NODE_BLUR }, { "Desfoque de lente (Z)", CMP_NODE_DEFOCUS },
            { "Distorção de lente", CMP_NODE_LENS_DIST }, { "Kuwahara", CMP_NODE_KUWAHARA },
        };
        Compositor* comp = comp_create();
        printf("bench-compositor %dx%d (ms por avaliação, cache vazio)\n", w, h);
        for (size_t k = 0; k < sizeof stages / sizeof stages[0]; k++) {
            NodeTree* t = malloc(sizeof *t);
            comp_tree_default(t);
            int rl = ct_find_type(t, CMP_NODE_RLAYERS), go = ct_find_type(t, CMP_NODE_GROUP_OUTPUT);
            int n = nodetree_add_node(t, stages[k].type, 200, 0);
            if (stages[k].type == CMP_NODE_GLARE) t->nodes[n].in[1][0] = CMP_GLARE_BLOOM;
            if (stages[k].type == CMP_NODE_BLUR) t->nodes[n].in[1][0] = t->nodes[n].in[1][1] = 20.0f;
            if (stages[k].type == CMP_NODE_DEFOCUS) {
                t->nodes[n].in[ct_in(t, n, "use_zbuffer")][0] = 1.0f;
                t->nodes[n].in[ct_in(t, n, "f_stop")][0] = 2.0f;
                nodetree_link(t, rl, CMP_RL_DEPTH, n, 1);
            }
            if (stages[k].type == CMP_NODE_LENS_DIST) t->nodes[n].in[2][0] = 0.1f;
            nodetree_link(t, rl, 0, n, 0);
            nodetree_link(t, n, 0, go, 0);
            double best = 1e9;
            for (int r = 0; r < 3; r++) best = fmin(best, ct_bench_one(comp, t, &in, false));
            printf("  %-24s %8.1f\n", stages[k].name, best);
            free(t);
        }
        // The whole stack in a chain, and a value change at its end (the cache keeps the rest)
        NodeTree* t = malloc(sizeof *t);
        comp_tree_default(t);
        int rl = ct_find_type(t, CMP_NODE_RLAYERS), go = ct_find_type(t, CMP_NODE_GROUP_OUTPUT);
        nodetree_unlink_input(t, go, 0);
        int prev = rl, last = -1;
        int chain[] = { CMP_NODE_GLARE, CMP_NODE_COLOR_BALANCE, CMP_NODE_DEFOCUS, CMP_NODE_LENS_DIST, CMP_NODE_EXPOSURE };
        for (size_t k = 0; k < sizeof chain / sizeof chain[0]; k++) {
            int n = nodetree_add_node(t, chain[k], 200.0f * (float)k, 0);
            if (chain[k] == CMP_NODE_GLARE) t->nodes[n].in[1][0] = CMP_GLARE_BLOOM;
            if (chain[k] == CMP_NODE_DEFOCUS) {
                t->nodes[n].in[ct_in(t, n, "use_zbuffer")][0] = 1.0f;
                t->nodes[n].in[ct_in(t, n, "f_stop")][0] = 2.0f;
                nodetree_link(t, rl, CMP_RL_DEPTH, n, 1);
            }
            nodetree_link(t, prev, 0, n, 0);
            prev = last = n;
        }
        nodetree_link(t, last, 0, go, 0);
        double full = 1e9, change = 1e9;
        for (int r = 0; r < 3; r++) {
            full = fmin(full, ct_bench_one(comp, t, &in, false));
            t->nodes[last].in[1][0] = 0.1f * (float)(r + 1); // the Exposure
            change = fmin(change, ct_bench_one(comp, t, &in, true));
        }
        printf("  %-24s %8.1f\n  %-24s %8.1f\n", "Pilha inteira", full, "Mudar só a Exposição", change);
        free(t);
        comp_free(comp);
        free(color);
        free(depth);
    }
}

// `tlender_tests compositor-scene <file>`: Blender's startup scene with spheres and an emissive one, a ground, and a
// compositing tree Render Layers > Glare (Bloom) > Color Balance > Defocus (by depth) > Group Output + Viewer, for the
// app's Compositing tab.
static int make_compositor_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    int ground = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, -1));
    s.objects[ground].scale = v3(12, 12, 1);
    for (int k = 0; k < 4; k++) scene_add_primitive(&s, PRIM_UV_SPHERE, v3(-6.0f + 3.0f * (float)k, 4.0f + 3.0f * (float)k, 0));
    int glow = scene_add_material(&s, "Brilhante");
    if (glow >= 0) {
        NodeTree* mt = s.materials[glow].tree;
        nodetree_init(mt);
        int e = nodetree_add_node(mt, NODE_EMISSION, 0, 0), o = nodetree_add_node(mt, NODE_OUTPUT_MATERIAL, 250, 0);
        mt->nodes[e].in[0][0] = 1.0f, mt->nodes[e].in[0][1] = 0.6f, mt->nodes[e].in[0][2] = 0.2f;
        mt->nodes[e].in[1][0] = 8.0f;
        nodetree_link(mt, e, 0, o, 0);
        int sp = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(2.5f, -1.0f, 0.5f));
        s.objects[sp].scale = v3(0.4f, 0.4f, 0.4f);
        object_set_material(&s.objects[sp], glow);
    }
    s.render.res_x = 960, s.render.res_y = 540, s.render.samples = 32;
    s.comp_tree = malloc(sizeof *s.comp_tree);
    NodeTree* t = s.comp_tree;
    comp_tree_default(t);
    int rl = ct_find_type(t, CMP_NODE_RLAYERS), go = ct_find_type(t, CMP_NODE_GROUP_OUTPUT), vw = ct_find_type(t, CMP_NODE_VIEWER);
    nodetree_unlink_input(t, go, 0);
    nodetree_unlink_input(t, vw, 0);
    float x0 = t->nodes[rl].x;
    int g = nodetree_add_node(t, CMP_NODE_GLARE, x0 + 260, t->nodes[rl].y);
    t->nodes[g].in[1][0] = CMP_GLARE_BLOOM;
    t->nodes[g].in[ct_in(t, g, "Highlights Threshold")][0] = 0.8f;
    int cb = nodetree_add_node(t, CMP_NODE_COLOR_BALANCE, x0 + 500, t->nodes[rl].y);
    t->nodes[cb].in[ct_in(t, cb, "Color Gain")][0] = 1.1f, t->nodes[cb].in[ct_in(t, cb, "Color Gain")][2] = 0.9f;
    int df = nodetree_add_node(t, CMP_NODE_DEFOCUS, x0 + 760, t->nodes[rl].y);
    t->nodes[df].in[ct_in(t, df, "use_zbuffer")][0] = 1.0f;
    t->nodes[df].in[ct_in(t, df, "f_stop")][0] = 2.8f;
    nodetree_link(t, rl, 0, g, 0);
    nodetree_link(t, g, 0, cb, 0);
    nodetree_link(t, cb, 0, df, 0);
    nodetree_link(t, rl, CMP_RL_DEPTH, df, 1);
    t->nodes[go].x = t->nodes[vw].x = x0 + 1020;
    nodetree_link(t, df, 0, go, 0);
    nodetree_link(t, df, 0, vw, 0);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_compositor_all(void) {
    test_compositor_blender();
    test_compositor_blend();
    test_compositor_tlend();
}

static int test_compositor_main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[1], "compositor-scene") == 0) return make_compositor_scene(argv[2]);
    if (argc > 1 && strcmp(argv[1], "bench-compositor") == 0) {
        test_compositor_bench();
        return 0;
    }
    test_compositor_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
