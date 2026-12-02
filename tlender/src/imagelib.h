// The scene's images (Blender's bpy.data.images): a list of named image datablocks with their file (or the
// parameters of a generated image), color space and users. Image Texture nodes keep the file path (Node.image), so
// whatever puts a path in a node (the importers, the file dialog) shows up here: imagelib_sync adds every image a
// node uses and counts the users. Pure data (no UI), also in the tests; the pixels come from image_cache_get.
//
// Generated images (Blender's Image > New: Blank, UV Grid, Color Grid) have no file: their path is a key that holds
// the parameters ("generated:<id>:<type>:<w>:<h>:<r>:<g>:<b>:<a>"), and image_cache_get makes the pixels from it,
// so the nodes, the renderers and the viewport use them like any other image.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "image.h"
#include "nodes.h"
#include "scene.h"
#include "video_in.h"

#define IMAGE_GEN_PREFIX "generated:"
#define IMAGE_GEN_MAX_SIZE 16384

typedef enum ImageGenType { IMAGE_GEN_BLANK = 0, IMAGE_GEN_UV_GRID, IMAGE_GEN_COLOR_GRID, IMAGE_GEN_COUNT } ImageGenType;

// Parameters of a generated image (Blender's New Image).
typedef struct ImageGen {
    int id;          // tells apart images made with the same parameters
    int type;        // ImageGenType
    int width, height;
    float color[4];  // Blank: the fill (display values, alpha 1 without Alpha)
} ImageGen;

#define IMAGE_TILE_LABEL_LEN 64

// One tile of a UDIM image (Blender's ImageTile).
typedef struct SceneImageTile {
    int number;                       // 1001...2000
    char label[IMAGE_TILE_LABEL_LEN]; // "" shows the number
    bool generated;                   // pixels from gen (New Image > Tiled, Fill Tile) until the tiles are saved
    ImageGen gen;
} SceneImageTile;

typedef struct SceneImage {
    char name[TL_NAME_LEN];       // unique in the scene ("brick.png", "brick.png.001", "Untitled")
    char path[TL_IMAGE_PATH_LEN]; // the file (UTF-8), or a generated image's key; with "<UDIM>" / "<UVTILE>": tiled
    int colorspace;               // IMAGE_COLORSPACE_* (the nodes using it follow)
    int users;                    // Image Texture nodes using it (imagelib_sync)
    // Source "UDIM Tiles" (a tiled path): the tiles sorted by number (at least one once synced) and the active one
    // (an index). A plain image has none.
    SceneImageTile* tiles;
    int tile_count;
    int active_tile;
    // Source (Blender's image.source; the generated and UDIM ones come from the path): a single file, an image
    // sequence (path: its first file, or a name with '#'), a movie (video_in.h). user: the frames the Image Texture
    // nodes show (Blender's node ImageUser: Frames, Start Frame, Offset, Cyclic, Auto Refresh).
    int source; // ImageSource
    ImageUser user;
    unsigned shown_tick; // runtime: imagelib_tick's count when an editor last showed it (imagelib_cache_get)
} SceneImage;

typedef enum ImageSource {
    IMAGE_SOURCE_FILE = 0,
    IMAGE_SOURCE_SEQUENCE,
    IMAGE_SOURCE_MOVIE,
    IMAGE_SOURCE_TILED,     // a "<UDIM>" path (imagelib_source)
    IMAGE_SOURCE_GENERATED, // a "generated:" key
    IMAGE_SOURCE_COUNT
} ImageSource;
const char* imagelib_source_name(int source); // msgid
const char* imagelib_source_id(int source);   // Blender's enum ("FILE", "SEQUENCE", "MOVIE", "TILED", "GENERATED")
int imagelib_source_from_id(const char* id);  // -1

void imagegen_default(ImageGen* g); // Blender's: 1024 x 1024, black, Blank
bool imagelib_is_generated(const char* path);
// The parameters in a generated image's key; false for anything else.
bool imagelib_generated_params(const char* path, ImageGen* g);
void imagelib_generated_key(const ImageGen* g, char* out, size_t cap);
const char* imagegen_type_name(int type); // msgid
const char* imagelib_colorspace_name(int colorspace); // "sRGB", "Non-Color" (Blender's names, not translated)

// --- The list ---
int imagelib_find(const Scene* s, const char* path);      // index of the image with that path, -1
int imagelib_find_name(const Scene* s, const char* name); // -1
// Lowest free name from base, like Blender ("name", "name.001"...); except: an image index not to compare with.
void imagelib_unique_name(const Scene* s, const char* base, int except, char* out, size_t cap);
// The image of a file (the existing one when the path is already there). name NULL: the file's name. -1 without
// memory or for an empty path.
int imagelib_add(Scene* s, const char* path, const char* name, int colorspace);
// A new generated image (Blender's Image > New), sRGB; name NULL or "": "Untitled". Size clamped to 1..16384.
int imagelib_new_generated(Scene* s, const char* name, int type, int width, int height, const float color[4]);
void imagelib_rename(Scene* s, int index, const char* name); // a taken name becomes the lowest free "name.NNN"
// Removes an image: the nodes using it lose it (Blender's Delete). The other images keep their order.
void imagelib_remove(Scene* s, int index);
// Images without users go away (Blender's Purge Unused Data for images); returns how many.
int imagelib_purge(Scene* s);
// Color space of the image and of every node using it.
void imagelib_set_colorspace(Scene* s, int index, int colorspace);
// Points the image at another file (Blender's Replace): the nodes using it follow. False when another image already
// has that path.
bool imagelib_replace(Scene* s, int index, const char* path);
// Puts the image in an Image Texture node (its path and color space); index -1 clears the node's image.
void imagelib_assign(Scene* s, Node* n, int index);
// Adds the images the Image Texture nodes use (in material and node order; a new image takes the first node's color
// space) and counts each image's users. Cheap: call when the list is shown, after loading and before saving.
void imagelib_sync(Scene* s);
// Name to show for a node's image: the image's, else the file's name; "" for "".
const char* imagelib_display_name(const Scene* s, const char* path);
// Writes an image as a PNG (straight alpha, as png_write_rgba wants it). False with the reason in err.
bool imagelib_save_png(const char* key, const char* path, char* err, size_t err_cap);
// Deep copy of a list (undo). False without memory (dst left empty).
bool imagelib_copy(SceneImage** dst, int* dst_count, const SceneImage* src, int count);
// Frees the tile lists of a list's images (the array itself stays).
void imagelib_free_tiles(SceneImage* images, int count);

// --- UDIM tiles (Blender's Source: UDIM Tiles) ---
bool imagelib_is_tiled(const SceneImage* im); // a "<UDIM>" / "<UVTILE>" path
// What a tile shows: its label, else its number.
const char* imagelib_tile_label(const SceneImageTile* t, char* buf, size_t cap);
// The key a tile takes its pixels from: its generated image, else the file of its number ("" for an unfilled tile of a
// generated image: no pixels).
void imagelib_tile_source(const SceneImage* im, const SceneImageTile* t, char* out, size_t cap);
int imagelib_tile_find(const SceneImage* im, int number); // index of the tile, -1
// Blender's Add Tile default number: the first gap after the tiles from the first one, else one past the last.
int imagelib_tile_next_free(const SceneImage* im);
// Blender's Add Tile: `count` tiles from `number` (the numbers taken are skipped, as are those past 2000) with the
// label; fill: each one generated with gen (else the file of its number, or nothing for a generated image). The last
// one made becomes the active tile. Returns how many were made.
int imagelib_tile_add(Scene* s, int index, int number, int count, const char* label, bool fill, const ImageGen* gen);
// Blender's Remove Tile: not the last one. The active tile stays in range.
bool imagelib_tile_remove(Scene* s, int index, int tile_index);
// Blender's Fill Tile: the tile becomes a generated image.
void imagelib_tile_fill(Scene* s, int index, int tile_index, const ImageGen* gen);
void imagelib_tile_set_label(Scene* s, int index, int tile_index, const char* label);
// The tile list of a tiled image from its folder (Blender's detection): the files found, else tile 1001.
void imagelib_detect_tiles(Scene* s, int index);
// Blender's Open with UDIM detection: "brick.1001.png" (with its neighbors in the folder, or alone) becomes the tiled
// image "brick.<UDIM>.png" with its tiles; other files open as a plain image. The existing image of the path is
// returned. -1 for an empty path or without memory.
int imagelib_open(Scene* s, const char* path, int colorspace);
// Source Single Image <-> UDIM Tiles (Blender's Source field). To tiled: the file name gets the token (false when it
// has no tile number, like "brick.png") and the tiles are detected; a generated image keeps its pixels as tile 1001.
// To single: tile 1001's file or generated image (else the first tile's). The nodes follow.
bool imagelib_set_tiled(Scene* s, int index, bool tiled);
// A new generated UDIM image (Blender's New Image with Tiled): tile 1001 generated with the parameters.
int imagelib_new_generated_tiled(Scene* s, const char* name, int type, int width, int height, const float color[4]);
// Blender's Save for a tiled image: every tile as a PNG at `pattern` (a path with "<UDIM>" or "<UVTILE>"; a file name
// like "brick.1001.png" gets the token, one without a tile number ".<UDIM>" before the extension). The image then points
// at the files (its generated tiles become files) and the nodes follow. False with the reason in err (the tiles written
// so far stay).
bool imagelib_save_tiles(Scene* s, int index, const char* pattern, char* err, size_t err_cap);
// Puts a tile list in a tiled image (the importers: Blender's ImageTile list): copied, sorted, repeated numbers and numbers
// outside 1001..2000 left out; none: the tiles found in the folder.
bool imagelib_set_tiles(Scene* s, int index, const SceneImageTile* tiles, int count, int active);
// The cache entry of an image of the list, with its tiles set first (the editors: an image no node uses yet).
const TlImage* imagelib_cache_get(Scene* s, int index);

// --- Movies and image sequences (Blender's sources Movie and Image Sequence; video_in.h) ---
// The image's source: the field, or Tiled / Generated from its path.
int imagelib_source(const SceneImage* im);
// VIDEO_MOVIE / VIDEO_SEQUENCE for an animated image, VIDEO_NONE for the rest.
int imagelib_video_kind(const SceneImage* im);
// Blender's Source field: Single Image, Image Sequence, Movie, UDIM Tiles (Generated is only for generated images).
// A movie or sequence gets Blender's frames for it (image_user_for_video). False when the image cannot have it (a
// still without a number as a sequence, a generated image as a movie...).
bool imagelib_set_source(Scene* s, int index, int source);
// Blender's Open, with movies and sequences: a movie file opens as Movie, a numbered file with numbered neighbors
// (shot_0001.png, shot_0002.png...) as Image Sequence, the frames set; UDIM tiles and stills as imagelib_open.
int imagelib_open_media(Scene* s, const char* path, int colorspace);
// Puts the frame of every animated image that something shows at the scene frame into its cache entry (the
// renderers and the viewport read it there; the users' ImageUser decides). wait: decoded now (the renders); else the
// image keeps its frame until the decoder has the new one. prefetch: the frames of the next scene frames asked for
// (playing). True when some image changed.
bool imagelib_update_frames(const Scene* s, int frame, bool wait, int prefetch);
// The app, every UI frame (app_video_tick), before imagelib_update_frames: textured views (Material Preview, Rendered,
// Solid with Texture color) show every image of the materials; without one, a movie or a sequence follows the timeline
// only while an editor shows it (Image Editor, UV Editor, Rotoscope: imagelib_cache_get in the last frames). Out of the
// app (tests, renders) every image follows, as before.
void imagelib_tick(bool textured_views);
bool imagelib_in_sight(const SceneImage* im); // follows the timeline while playing (imagelib_tick's rule)
// The frame number an image shows at a scene frame (its user), -1 for a still.
int imagelib_frame_at(const SceneImage* im, int scene_frame);
