// Image files in: every format Blender opens, by readers of Tlender's own (no library), and the Windows Imaging
// Component for the ones that need a codec of the system (AVIF / HEIF, GIF, ICO, JPEG XR). image.c reads through here:
// the Image Texture's files, the image list, the image editors, the sequences (video_in.c).
//  - 8-bit results: PNG (any depth, palette), JPEG, TGA, BMP, TIFF (integer), PSD (8 / 16 bits), Iris / SGI, WebP (VP8 and
//    VP8L), JPEG 2000 (JP2 / J2K), DDS (BC1-BC5, BC7, uncompressed), WIC formats. 16-bit samples are rounded to 8 bits.
//  - float results (scene linear): OpenEXR (scanline and tiled, multi-part, layers; none, RLE, ZIPS, ZIP, PIZ, PXR24,
//    B44, B44A, DWAA, DWAB), Radiance HDR, float TIFF, 32-bit PSD, DDS (BC6H, half / float), DPX and Cineon.
// No GPU, no ImGui: also in the tests.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct ImageDecoded {
    int w, h;
    uint8_t* rgba8; // 8-bit RGBA, top row first, straight alpha (NULL for a float image)
    float* rgbaf;   // RGBA floats, top row first (float images)
    uint16_t* rgba16; // a 16-bit PNG's samples too (RGBA16, top row first, straight alpha), NULL otherwise
    char format[16]; // "PNG", "TIFF"... (the format that read it)
} ImageDecoded;

void image_decoded_free(ImageDecoded* d);
// Decodes a file's bytes by its first bytes (name: the file name, for the formats without a signature: TGA, ICO).
bool image_decode_bytes(const uint8_t* data, size_t len, const char* name, ImageDecoded* out, char* err, size_t err_cap);
bool image_read_file(const char* path_utf8, ImageDecoded* out, char* err, size_t err_cap);
// The format of a file's bytes ("" when unknown), and whether the extension is one image_read_file opens (the file
// dialogs' lists).
const char* image_format_of(const uint8_t* data, size_t len, const char* name);
bool image_extension_supported(const char* path);
// The file dialogs' list of every image extension ("png;jpg;..."), and the same with the movie containers.
const char* image_extensions_filter(void);
const char* image_video_extensions_filter(void);
// 8-bit RGBA from a decoded image (a float image through the sRGB curve, clamped), top row first (malloc'd).
uint8_t* image_decoded_to_rgba8(const ImageDecoded* d);

// The readers (same contract: false with the reason in err; out filled on success).
bool image_decode_tga(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_bmp(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_sgi(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_psd(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_tiff(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_dds(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_dpx(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_cineon(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_webp(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_jp2(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_exr(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);
bool image_decode_wic(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap);

// BCn blocks (DDS; also the tests): one 4 x 4 block into 16 RGBA texels (row-major). BC6H gives floats.
void bc1_block(const uint8_t* b, uint8_t out[64], bool bc1_alpha);
void bc2_block(const uint8_t* b, uint8_t out[64]);
void bc3_block(const uint8_t* b, uint8_t out[64]);
void bc4_block(const uint8_t* b, uint8_t out[16], bool is_signed); // one channel
void bc7_block(const uint8_t* b, uint8_t out[64]);
void bc6h_block(const uint8_t* b, float out[48], bool is_signed);    // RGB

// Shared helpers of the readers (image_read.c).
void imgr_err(char* err, size_t cap, const char* msgid);
bool imgr_alloc8(ImageDecoded* out, int w, int h, char* err, size_t cap);
bool imgr_allocf(ImageDecoded* out, int w, int h, char* err, size_t cap);
float imgr_half(uint16_t h);
// PackBits (TIFF, PSD, Iris-like): decodes into out (cap bytes); the bytes read, 0 when damaged.
size_t imgr_packbits(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
// zlib (raw deflate with the 2-byte header) into out of exactly cap bytes (fbx_inflate).
bool imgr_inflate(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
