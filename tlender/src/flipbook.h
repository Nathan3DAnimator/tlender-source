// Flipbooks of volumes for game engines (plan item S12): the frames of a smoke / fire volume ray marched from the front
// (the object's -Y, X to the right, Z up) into one atlas, tiles left to right and top to bottom, as EmberGen's and
// Houdini's flipbook exports. Besides the color (the PNG atlas of File > Export > OpenVDB > Flipbook):
//   - motion vectors: the gas velocity seen from the front, averaged along each ray by what each step adds to the
//     opacity, in tiles per flipbook frame (x to the right, y up; a value of 0.1 = a tenth of the tile per frame),
//     carried past the smoke's edge inside the tile (the nearest covered texel's: an engine reads around the smoke). An
//     engine blends two frames by moving each one along the vectors (the "flipbook motion vectors" technique) instead of
//     cross-fading;
//   - six-way lightmaps (Unity VFX Graph's "six-way lighting"): the smoke lit from each of the six directions, two RGBA
//     textures in the order of Unity's figures: A = right (+X), top (+Z), back (+Y, behind the smoke) and the alpha; B =
//     left (-X), bottom (-Z), front (-Y, the camera's side) and the flame's emission. Straight (not premultiplied) values.
// The files: <name>.exr (color, half), <name>_mv.exr (vectors, 32-bit float), <name>_6way_a.exr / _6way_b.exr (half)
// and <name>.json (the grid, the frames, the frame rate and the conventions above).
//
// Reading (flipbook_read) takes those files, or any atlas whose name says its grid ("smoke_8x8.png": columns x rows);
// flipbook_sample is the "test engine": what an engine's flipbook material does with the atlas and its vectors.
// flipbook_import puts a flipbook in the scene: its frames as an image sequence on a plane facing -Y.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Scene;
struct IoReport;

typedef struct FlipbookOptions {
    int start, end, step;  // scene frames (step >= 1)
    int tile;              // pixels of a tile's side
    bool vectors, sixway;
    bool fixed_box;        // frame the tiles with box_lo..box_hi (virtual cells) instead of the box over the frames
    int box_lo[3], box_hi[3];
} FlipbookOptions;

typedef enum FlipbookVectorSource {
    FBV_NONE = 0, // no velocity anywhere: no vectors
    FBV_SIM,      // the simulation's velocity (simulated again frame by frame for it)
    FBV_FILE,     // a vec3 grid "velocity" / "vel" / "v" of the volume's files
} FlipbookVectorSource;

typedef struct Flipbook {
    int cols, rows, frames;
    int tile_w, tile_h;    // pixels
    int w, h;              // the atlas
    float fps;             // flipbook frames per second (the scene's fps / step)
    float size[2];         // a tile's width and height in the volume object's units (0: unknown)
    float* color;          // w * h * 4: linear straight RGB and alpha, top row first
    float* motion;         // w * h * 4 or NULL: x, y in tiles per flipbook frame, 0, alpha
    float* sixway[2];      // w * h * 4 or NULL (A, B as above)
    int vector_source;     // FlipbookVectorSource (render); FBV_FILE after reading vectors
    int vector_frames;     // frames that had a velocity (render)
    int box_lo[3], box_hi[3]; // the framing used (render)
} Flipbook;

void flipbook_free(Flipbook* fb);
// Renders a volume object's flipbook. The scene is left at the frame it was at. A simulated domain is simulated again
// from its start when vectors are asked for (the velocity is only there while simulating); a baked one has none.
bool flipbook_render(struct Scene* s, int object, const FlipbookOptions* o, Flipbook* out, char* err, size_t cap);
// The 8-bit atlas of the PNG flipbook (display: straight^(1/2.2)), malloc'd w * h * 4.
uint8_t* flipbook_rgba8(const Flipbook* fb);
// Writes the EXR files and the .json next to `path` (its extension replaced). files: how many were written.
bool flipbook_write(const Flipbook* fb, const char* path, int* files, char* err, size_t cap);
// Reads a flipbook from its .json or an atlas (.exr / .png...) with its companions when they are there.
bool flipbook_read(const char* path, Flipbook* out, char* err, size_t cap);
// The test engine: the flipbook at time t (flipbook frames from 0, fractional; past the end holds the last) at (u, v)
// of the tile (0..1, v up). With vectors, frame A is sampled at uv - mvA * f and frame B at uv + mvB * (1 - f) (f the
// fraction), else the two are cross-faded. out: premultiplied RGB and alpha.
void flipbook_sample(const Flipbook* fb, float u, float v, float t, bool vectors, float out[4]);
// The frame atlas size and the tile of frame f (top-left pixel).
void flipbook_tile_origin(const Flipbook* fb, int f, int* x, int* y);
// Imports a flipbook: its frames written as a numbered sequence in "<name>_quadros" next to it, a plane facing -Y with
// a material showing them (emission = the color, alpha = the alpha), playing one tile per scene frame from the scene's
// start, repeating. The plane's size: the .json's, else 2 m wide.
bool flipbook_import(struct Scene* s, const char* path, struct IoReport* rep, char* err, size_t cap);
// Whether a path is something flipbook_read takes (an image or a flipbook .json).
bool flipbook_path(const char* path);
