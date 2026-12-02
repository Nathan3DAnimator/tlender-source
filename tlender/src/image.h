// PNG and JPEG files: a minimal PNG writer (8-bit RGBA, uncompressed deflate blocks; readable by any viewer) and a
// complete reader (zlib inflate, filters, Adam7, every color type and bit depth), plus the cache of
// images used by Image Texture nodes.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TL_IMAGE_PATH_LEN 260

bool png_write_rgba(const char* path_utf8, const uint8_t* rgba, int width, int height);

// Decodes a PNG into 8-bit RGBA, top row first (malloc'd; NULL on error, with the reason in err).
// 16-bit samples are rounded to 8 bits; tRNS transparency becomes alpha.
uint8_t* png_decode_rgba(const uint8_t* data, size_t len, int* width, int* height, char* err, size_t err_cap);
// Reads a PNG or a JPEG file (by its first bytes) into 8-bit RGBA, top row first.
uint8_t* png_read_rgba(const char* path_utf8, int* width, int* height, char* err, size_t err_cap);
// png_decode_rgba (image.c) that also gives a 16-bit file's samples: *out16 = RGBA16, top row first, straight alpha
// (malloc'd; NULL for 8-bit and lower depths).
uint8_t* png_decode_rgba16(const uint8_t* data, size_t len, int* width, int* height, uint16_t** out16, char* err, size_t err_cap);
// Decodes a JPEG (image_jpeg.c: baseline and progressive, the pixels libjpeg gives) into 8-bit RGBA, top row first.
uint8_t* jpeg_decode_rgba(const uint8_t* data, size_t len, int* width, int* height, char* err, size_t err_cap);
void jpeg_tables_init(void); // the color tables, built once (before decoding on several threads)

// An image as the renderers use it: RGBA8 texels (R in the low byte), bottom row first like Blender's
// images, color associated with alpha (premultiplied, as Cycles stores byte images).
typedef struct TlImage TlImage;
struct TlImage {
    char path[TL_IMAGE_PATH_LEN];
    int width, height;
    uint32_t* texels; // NULL when the file could not be read (error says why)
    bool has_alpha;   // some texel has alpha < 1
    int revision;     // bumped on every (re)load
    char error[160];
    uint32_t* raw;    // runtime (image_texels): the file's own texels and the opaque ones, made on the first
    uint32_t* opaque; // request of an image with alpha
    // A tiled image (image_key_is_tiled): no texels of its own (texels NULL); its tiles sorted by number, each one a
    // cache entry of its own (texels NULL when the tile cannot be read). width/height: the first readable tile's.
    int tile_count;
    int* tile_number;
    const struct TlImage** tile;
    bool tiles_given; // the list came from image_cache_set_tiles (else found in the folder)
    // Float images (.hdr, .exr: image_hdr.c): the linear RGBA floats (bottom row first) and the RGBE texels the
    // renderers read (KIMG_FORMAT_RGBE); texels then holds an 8-bit sRGB view of them (thumbnails, the viewport).
    float* hdr;
    uint32_t* rgbe;
    // Movies and image sequences (video_in.h): the entry holds one frame at a time, put there by video_in_show
    // (raw then comes with it). anim_kind: VideoKind (0: a still image); anim_frame: the frame shown (-1: none yet).
    int anim_kind;
    int anim_frame;
    // Images made on the GPU (the Texture Graph's live outputs, texgraph_gpu.h): gpu_rev counts the device's content
    // (image_cache_gpu_touch: same size, no new revision), cpu_rev what texels holds; texels is read back on demand
    // (image_texels, image_kernel_texels) while they differ. 0 and 0 for every other image.
    uint32_t gpu_rev, cpu_rev;
    // 16-bit images (a 16-bit PNG, a Texture Graph's live output): the samples as the renderers read them
    // (KIMG_FORMAT_RGBA16: two words per texel, R | G << 16 and B | A << 16, straight alpha, bottom row first); texels
    // then holds the 8-bit view (the viewport, thumbnails). NULL otherwise.
    uint32_t* tex16;
    // The file as last read (image_cache_watch): its size and modification time; mtime 0 for an image that is not a
    // file of its own (generated, a provider's), -1 for a file that was not there.
    int64_t file_size, file_mtime;
};

// Reads a PNG, JPEG, Radiance HDR or OpenEXR file into a TlImage of its own (not the cache; any thread): texels, the
// float data of float images, and raw when it has alpha. False with the reason in im->error. image_data_free frees
// the buffers (the struct stays).
bool image_load_file(TlImage* im, const char* path_utf8);
void image_data_free(TlImage* im);
// The cache entry of an animated key (a movie, an image sequence): made when missing, an existing still entry becomes
// animated (it keeps its pixels until a frame comes). Main thread.
TlImage* image_cache_animated_entry(const char* key, int kind);
// An animated entry becomes a still image again (its file read).
void image_cache_make_still(const char* key);

// Generated images (imagelib.c): their key ("generated:...") holds the parameters the cache makes the pixels from
// (RGBA8, top row first, like png_read_rgba).
bool image_is_generated(const char* key);
uint8_t* image_generated_rgba(const char* key, int* width, int* height, char* err, size_t err_cap);
// Keys served by another module (the texturing's "texset:" images, texpaint.h): the pixels come from fn (RGBA8, top row
// first, malloc'd), like a generated image. One provider per prefix (up to 4).
typedef uint8_t* (*ImageKeyProvider)(const char* key, int* width, int* height, char* err, size_t err_cap);
void image_set_key_provider(const char* prefix, ImageKeyProvider fn);
// Keys of float images served by another module (the sky's "sky:" bakes, sky.h): linear RGBA floats, top row first,
// malloc'd; the cache keeps them as a float image (hdr + RGBE texels). Up to 8 providers of each kind.
typedef float* (*ImageFloatProvider)(const char* key, int* width, int* height, char* err, size_t err_cap);
void image_set_float_provider(const char* prefix, ImageFloatProvider fn);
bool image_key_provided(const char* key);
// Reloads every cached image whose key starts with prefix (a provider's data changed).
void image_cache_reload_prefix(const char* prefix);
// Forgets the plain (not tiled) images whose key starts with prefix: temporary keys nothing else points to (the
// library's thumbnails, once their render copied the texels).
void image_cache_drop_prefix(const char* prefix);

// Which texels a renderer reads (Cycles' choice from the color space and the image's alpha mode).
typedef enum ImageTexels {
    IMAGE_TEXELS_ASSOCIATED, // color times alpha (Straight color images)
    IMAGE_TEXELS_RAW,        // as in the file (data images, Premultiplied and Channel Packed)
    IMAGE_TEXELS_OPAQUE,     // as in the file with alpha 1 (alpha mode None)
} ImageTexels;
// The texels of that kind (main thread only); the associated ones when another kind cannot be made.
const uint32_t* image_texels(const TlImage* im, ImageTexels kind);

// Cached image of a file (or of a generated image's key), loaded on first use (main thread only). NULL for an empty
// path.
const TlImage* image_cache_get(const char* path_utf8);
// Reads the file again (Blender's Reload).
void image_cache_reload(const char* path_utf8);
// The cached images whose files another program wrote again (a texture exported over from Substance, Photoshop...)
// are read again by themselves (bug #140): call every frame with the time in seconds; a few files are checked per call,
// every image about once a second. Returns how many were reloaded (the caller redraws).
int image_cache_watch(double now);
// The files of these keys not in the cache yet, decoded at once on the thread pool (main thread only; PNG and JPEG
// files: their decoders keep no state but tables built here first). The other keys load on first use, as before.
// A scene's textures, asked one by one on the first frame, took that frame tens of seconds.
void image_cache_prefetch(const char* const* keys, int n);
void image_cache_clear(void);

// --- UDIM tiles (Blender's tiled images, source "UDIM Tiles") ---
// A tiled image's key has a token for the tile number: "<UDIM>" (1001, 1002...) or "<UVTILE>" (u1_v1 = 1001,
// u2_v1 = 1002, u1_v2 = 1011). Tile n covers the UVs [(n - 1001) % 10, +1) x [(n - 1001) / 10, +1).
#define IMAGE_UDIM_FIRST 1001
#define IMAGE_UDIM_MAX 2000 // Blender's IMA_UDIM_MAX: 10 columns x 100 rows
bool image_key_is_tiled(const char* key);
// The key of one tile: the token replaced by the tile's number ("<UVTILE>": u<col + 1>_v<row + 1>).
void image_tile_key(const char* pattern, int tile, char* out, size_t cap);
// Blender's BKE_image_ensure_tile_token on the file name: "brick.1001.png" -> "brick.<UDIM>.png" (the last 4-digit
// number from 1000 to 2999 between '.', '_' or '-'), "a_u1_v1.png" -> "a_<UVTILE>.png". A name that already has a
// token stays. False when the name has neither.
bool image_tile_tokenize(const char* path, char* out, size_t cap);
// Blender's BKE_image_get_tile_info: the tiles of a pattern found in its folder (sorted; at most cap). -1 when no file
// matches or a matching one is outside 1001..2000 (then Blender does not take the file as tiled).
int image_detect_tiles(const char* pattern, int* tiles, int cap);
// Where each tile of a tiled cache entry takes its pixels from: a file or a generated image's key.
typedef struct ImageTileSource {
    int number;
    char key[TL_IMAGE_PATH_LEN];
} ImageTileSource;
// Sets the tiles of a tiled entry (made when missing; the image list does it in imagelib_sync), sorted by number (a
// tile with key "" has no pixels). Nothing happens when they are the ones it has; otherwise its revision goes up.
void image_cache_set_tiles(const char* key, const ImageTileSource* tiles, int count);
// The cache entry of a key, NULL when nothing asked for it yet (nothing is loaded).
const TlImage* image_cache_peek(const char* key);
// The tile `number` of a tiled image (NULL when it has no such tile); for a plain image, the image itself for 1001.
const TlImage* image_tile_get(const TlImage* im, int number);
// What shows an image in a thumbnail or a size: the image itself, or a UDIM image's first readable tile (NULL: none).
const TlImage* image_first_tile(const TlImage* im);
// What the renderers copy to their texel buffer: the RGBE texels of a float image (format KIMG_FORMAT_RGBE = 1), else
// image_texels of that kind (KIMG_FORMAT_RGBA8 = 0).
const uint32_t* image_kernel_texels(const TlImage* im, ImageTexels kind, int* format);

// --- Images whose texels are made on the GPU (texgraph_gpu.h) ---
// The device's copy of an image's kernel texels: a VkBuffer (as void*), its bytes (the whole image_kernel_texels),
// its KIMG_FORMAT and a revision that goes up with its content. GPU renderers copy from it buffer to buffer.
typedef struct ImageGpuSource {
    void* buffer;
    uint64_t bytes;
    int format;
    uint32_t rev;
} ImageGpuSource;
typedef bool (*ImageGpuSourceFn)(const TlImage* im, ImageGpuSource* out);
// Reads an image's texels back into im->texels (same size); false: they stay as they were.
typedef bool (*ImageGpuSyncFn)(TlImage* im);
void image_set_gpu_hooks(ImageGpuSourceFn source, ImageGpuSyncFn sync);
bool image_gpu_source(const TlImage* im, ImageGpuSource* out); // false: none (a plain image)
// The content of a cached key changed on the GPU (its size did not): gpu_rev goes up, nothing is loaded.
void image_cache_gpu_touch(const char* key);
// How many times texels were read back from the GPU (tests: the GPU renderers read none).
int image_gpu_sync_count(void);
// What a renderer that reads texels follows: revision, and the GPU content of an image made there.
static inline uint64_t image_content_rev(const TlImage* im) {
    return im ? ((uint64_t)(uint32_t)im->revision << 32 | im->gpu_rev) : 0;
}
// How many 32-bit words image_kernel_texels gives (two per texel for KIMG_FORMAT_RGBA16).
size_t image_kernel_words(const TlImage* im);
// Keys served at 16 bits (the Texture Graph's live outputs): RGBA16 straight alpha, top row first, malloc'd. Up to 4.
typedef uint16_t* (*ImageKey16Provider)(const char* key, int* width, int* height, char* err, size_t err_cap);
void image_set_key16_provider(const char* prefix, ImageKey16Provider fn);
// New pixels for a cached entry (a background evaluation's result): RGBA16 top row first, taken; the revision goes up.
// Nothing happens when nothing asked for the key. Main thread.
void image_cache_put16(const char* key, uint16_t* s16, int w, int h);
// The texels a cache entry keeps, made from RGBA16 (any thread: a background job does the work): the 8-bit associated
// ones and, for an opaque image, the RGBA16 ones (NULL with alpha), bottom row first. bottom_first: the samples' order.
void image_texels_from_rgba16(const uint16_t* s16, int w, int h, bool bottom_first, uint32_t** texels, uint32_t** tex16,
                              bool* has_alpha);
// Those texels into a cached entry (taken; main thread, only pointers move); nothing when nothing asked for the key.
void image_cache_put_ready(const char* key, int w, int h, uint32_t* texels, uint32_t* tex16, bool has_alpha);
