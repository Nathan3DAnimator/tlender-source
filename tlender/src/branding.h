// The program's icon and splash image (data/branding): the Windows icon file (.ico with every size, built into the
// executable by data/branding/tlender.rc), and the placeholder art drawn by code until the final images come. No UI.
// To change them: run tools/make_branding.ps1 (from the user's images in data/branding/source: icon.png, icon_small.png and
// splash.png, 3:2) and then "tlender_tests branding data/branding" (icon.ico from icon.png, icon_small.png up to 48 px),
// then build.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// RGBA8, top row first (malloc'd): the placeholder icon (size x size) and splash (w x h), both drawn by code.
uint8_t* branding_placeholder_icon(int size);
uint8_t* branding_placeholder_splash(int w, int h);

// Area-average resample (alpha-weighted, so transparent edges stay clean). malloc'd RGBA8.
uint8_t* branding_resample(const uint8_t* rgba, int w, int h, int nw, int nh);

// An .ico with the sizes Windows asks for (16 ... 256; 256 as PNG, the rest as 32-bit bitmaps) from a square image.
bool branding_write_ico(const char* path, const uint8_t* rgba, int w, int h, char* err, size_t err_cap);
// The same with another image (small: the mark without the name) for the sizes up to small_max: 16 px reads a logo better.
bool branding_write_ico2(const char* path, const uint8_t* rgba, int w, int h, const uint8_t* small, int sw, int sh, int small_max,
                         char* err, size_t err_cap);
// The sizes an .ico holds (the tests read them back): count and the sizes into out.
int branding_read_ico_sizes(const char* path, int* out, int max);

// The mark (the colored T and ring) of the art on its near-black background, cut out on a transparent background: a
// square of out_size around it (RGBA8, top row first, malloc'd). bbox (optional): the square in the art (x, y, side, side).
uint8_t* branding_extract_logo(const uint8_t* rgba, int w, int h, int out_size, int* bbox);
