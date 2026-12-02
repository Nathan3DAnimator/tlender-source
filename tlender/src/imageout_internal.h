// Shared by the image writers (imageout*.c): a growable byte buffer and the per-format encoders.
#pragma once
#include "imageout.h"

typedef struct OBuf {
    uint8_t* p;
    size_t n, cap;
    bool fail;
} OBuf;

void ob_put(OBuf* b, const void* d, size_t n);
void ob_u8(OBuf* b, int v);
void ob_u16le(OBuf* b, int v);
void ob_u32le(OBuf* b, uint32_t v);
void ob_u16be(OBuf* b, int v);
void ob_u32be(OBuf* b, uint32_t v);
void ob_f32le(OBuf* b, float v);
void ob_zero(OBuf* b, size_t n);
// zlib stream of the data (compression 0 = stored blocks), malloc'd
uint8_t* ob_zlib(const uint8_t* in, size_t n, bool compress, size_t* out_len);

// The image's samples as the file stores them: `comps` channels (1 BW = luma of the display values, 3 RGB, 4 RGBA)
// per pixel, top row first; display values (non-float formats) or scene-linear ones (EXR, HDR). malloc'd.
float* imo_samples(const OutImage* im, int comps, bool linear);
int imo_comps(int color_mode);
uint16_t imo_float_to_half(float f);

// Encoders: the file's bytes into b (false + err on failure)
bool imo_exr(OBuf* b, const OutImage* im, const OutputSettings* o, bool multilayer, char* err, size_t cap);
bool imo_jp2(OBuf* b, const OutImage* im, const OutputSettings* o, char* err, size_t cap);
bool imo_webp(OBuf* b, const OutImage* im, const OutputSettings* o, char* err, size_t cap);
