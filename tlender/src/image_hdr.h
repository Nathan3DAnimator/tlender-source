// Float images (image_hdr.c): Radiance .hdr and OpenEXR (scanline; none, RLE, ZIPS, ZIP, PIZ) readers, RGBE packing.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The first bytes of an OpenEXR or a Radiance file.
bool image_bytes_are_hdr(const uint8_t* data, size_t len);
// RGBA floats, top row first (malloc'd; NULL with the reason in err). EXR: the R, G, B, A channels (a layer's
// "<layer>.R"... without plain ones; Y as gray), alpha 1 without one.
float* hdr_decode_rgba(const uint8_t* data, size_t len, int* width, int* height, char* err, size_t err_cap);
float* hdr_read_rgba(const char* path_utf8, int* width, int* height, char* err, size_t err_cap);
// Radiance's shared exponent texel (KIMG_FORMAT_RGBE): R, G, B mantissas in the low bytes, the exponent + 128 on top.
uint32_t rgbe_from_float(float r, float g, float b);
// A flat (not run-length) Radiance file of RGBA floats, top row first (tests, the world's baked maps).
bool hdr_write_radiance(const char* path_utf8, const float* rgba, int width, int height);
