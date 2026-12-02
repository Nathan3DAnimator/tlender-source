// A small SVG reader and rasterizer of our own (plan item MI7: icons per interface profile). Only the part of SVG that
// icon drawings need, read strictly: what it does not understand is an error with the reason, never drawn wrong.
//   <svg viewBox="x y w h">            (or width / height); the drawing is scaled to the square asked for
//   <g ...> ... </g>                    groups pass fill / stroke / their widths and opacities to what is inside
//   <path d="...">                      M L H V C S Q T Z, absolute and relative (no arcs: use circles or curves)
//   <rect x y width height rx>, <circle cx cy r>, <ellipse cx cy rx ry>, <line x1 y1 x2 y2>, <polyline points>,
//   <polygon points>
//   attributes: fill, stroke ("none", "#rgb", "#rrggbb", "currentColor"), stroke-width, opacity, fill-opacity,
//   stroke-opacity, fill-rule (nonzero | evenodd), stroke-linecap / stroke-linejoin (round, accepted and drawn round),
//   id, class (ignored); <title>, <desc> and comments are skipped. "transform" is refused.
// "currentColor" paints with the color the icon is drawn with (the tint), like the program's own icons; an explicit color
// keeps its color. Pure C, no ImGui (the tests use it).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SvgShape {
    float* pts;        // the outline flattened into polylines: x, y pairs
    int* runs;         // the point count of each polyline (a subpath)
    bool* closed;      // per subpath
    int run_count, pt_count;
    uint32_t fill, stroke; // 0xAARRGGBB; alpha 0: none. A color with SVG_CURRENT set paints with the tint
    float stroke_w;
    bool evenodd;
    float minx, miny, maxx, maxy; // the bounds, with the stroke
} SvgShape;
#define SVG_CURRENT 0x00ffffffu // in the rgb part with alpha > 0: "currentColor"

typedef struct SvgImage {
    float vx, vy, vw, vh; // the view box
    SvgShape* shapes;
    int count;
    bool uses_color;      // some shape has a color of its own (not currentColor): the icon is drawn in its colors
} SvgImage;

// Reads an SVG text. False with the reason in err (and nothing to free).
bool svg_parse(const char* text, size_t len, SvgImage* out, char* err, size_t err_cap);
void svg_free(SvgImage* img);

// Rasterizes into an RGBA buffer of size x size pixels (row stride in bytes), 4x4 samples per pixel, straight alpha.
// currentColor paints white (the tint is applied when drawing). Returns the number of pixels with any coverage.
int svg_rasterize(const SvgImage* img, int size, uint8_t* rgba, int stride);
