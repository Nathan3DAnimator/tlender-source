// 2D drawing over the view (Maya's Blue Pencil, SyncSketch; item AN-D 1 of the animation review): freehand strokes,
// lines, arrows and text drawn over the viewport by frame. Strokes belong to a drawing key (a layer and a frame) that is
// shown on its frame and after it: for `hold` frames, or until the next key of the layer (hold 0). The coordinates are
// fractions of the frame they are pinned to (0..1, x to the right, y down): the view's rectangle, or the camera's
// frame (they stay on the shot when the view zooms through the camera, and match the playblast's image).
// No ImGui: ui_anim_visual.c is the interface; the playblast composites the drawings with drawover_render_rgba.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define DRAWOVER_MAX_LAYERS 8
#define DRAWOVER_TEXT_LEN 128
#define DRAWOVER_LAYER_NAME 32

typedef enum DrawKind { DRAW_FREEHAND = 0, DRAW_LINE, DRAW_ARROW, DRAW_TEXT, DRAW_KIND_COUNT } DrawKind;
typedef enum DrawSpace { DRAW_SPACE_VIEW = 0, DRAW_SPACE_CAMERA } DrawSpace;

typedef struct DrawStroke {
    int layer, frame;  // the drawing key it belongs to
    uint8_t kind;      // DrawKind
    uint8_t space;     // DrawSpace
    float color[4];    // straight RGBA
    float width;       // fraction of the frame's height (0.004: 4 px of a 1080 image); text: the letters' height
    int count;         // points; a line or an arrow has 2, text 1 (its top left corner)
    float* pts;        // count (x, y) pairs, fractions of the frame
    float* pressure;   // count values 0..1 (a pen), NULL: full width everywhere
    char text[DRAWOVER_TEXT_LEN];
} DrawStroke;

typedef struct DrawKey {
    int layer, frame;
    int hold; // frames shown from `frame` (>= 1); 0: until the next key of the layer
} DrawKey;

typedef struct DrawLayer {
    char name[DRAWOVER_LAYER_NAME];
    bool hide, lock;
    float opacity;
} DrawLayer;

typedef struct Drawover {
    DrawLayer layers[DRAWOVER_MAX_LAYERS];
    int layer_count, layer_active;
    DrawKey* keys; // sorted by layer, then frame
    int key_count, key_cap;
    DrawStroke* strokes;
    int stroke_count, stroke_cap;
    // the drawings of the neighboring keys, faded (red before, green after, as the onion skin)
    bool onion;
    int onion_before, onion_after;
    bool in_playblast; // the playblast draws them over its frames
} Drawover;

void drawover_init(Drawover* d); // one layer, onion off, in the playblast
void drawover_free(Drawover* d);
bool drawover_copy(Drawover* dst, const Drawover* src); // deep; false without memory (dst empty)
bool drawover_empty(const Drawover* d); // no strokes (NULL counts as empty)

int drawover_layer_add(Drawover* d, const char* name); // the new layer becomes the active one; -1 when full
void drawover_layer_remove(Drawover* d, int layer);    // its keys and strokes go; the last layer stays (emptied)

// The key of the layer that shows at frame: the last key at or before it whose hold reaches it. -1: none.
int drawover_key_visible(const Drawover* d, int layer, int frame);
int drawover_key_find(const Drawover* d, int layer, int frame); // the key exactly on that frame, -1
int drawover_key_add(Drawover* d, int layer, int frame, int hold); // the existing one when there is one (hold set)
void drawover_key_remove(Drawover* d, int key);  // and its strokes
// Moves a key (and its strokes) to another frame; false when that frame has a key of the layer already.
bool drawover_key_move(Drawover* d, int key, int frame);
// The neighboring keys' frames before (dir < 0, nearest first) or after (dir > 0) frame on the layer. Returns how many.
int drawover_key_neighbors(const Drawover* d, int layer, int frame, int dir, int* frames, int cap);
// The key a stroke drawn at frame goes to (Blue Pencil's auto key): the key on that frame, or the visible one when its
// hold was set (an interval), else a new key on that frame with new_hold. -1 without memory or layer.
int drawover_key_for_drawing(Drawover* d, int layer, int frame, int new_hold);

// Adds a stroke to the key `key` (its layer and frame). pts: n (x, y) pairs; pressure may be NULL. Returns the index.
int drawover_stroke_add(Drawover* d, int key, int kind, int space, const float color[4], float width, const float* pts,
                        const float* pressure, int n, const char* text);
void drawover_stroke_remove(Drawover* d, int stroke);
int drawover_key_stroke_count(const Drawover* d, int key);
// The eraser at (x, y) with radius r (fractions of the frame's height; aspect = frame width / height) on the drawing
// of the layer shown at frame: the points of freehand strokes under it go (a stroke is split in two when needed), a
// line, an arrow or a text under it goes whole. Returns how many strokes changed.
int drawover_erase(Drawover* d, int layer, int frame, float x, float y, float r, float aspect);
// The strokes shown at frame (every visible layer): calls fn for each with the layer's opacity (onion ghosts not
// included).
typedef void (*DrawStrokeFn)(const DrawStroke* st, float opacity, void* user);
void drawover_each_visible(const Drawover* d, int frame, DrawStrokeFn fn, void* user);
int drawover_visible_count(const Drawover* d, int frame); // strokes shown at frame

// The file (.tlend, an optional block at the end): "drawover ..." and its lines. drawover_read reads from the line
// "drawover ..." already read; next gives the following lines. false when malformed.
void drawover_write(FILE* f, const Drawover* d);
bool drawover_read(Drawover* d, const char* first, bool (*next)(void* user, char* out, size_t cap), void* user);

// The drawings shown at frame painted over an RGBA8 image (w x h, top row first): the playblast's frames. The frame is
// the whole image (a playblast through the camera is the camera's frame, without the camera it is the view).
// Antialiased; text through the system's font (seq_text_mask). Returns how many strokes were painted.
int drawover_render_rgba(const Drawover* d, int frame, uint8_t* rgba, int w, int h);
