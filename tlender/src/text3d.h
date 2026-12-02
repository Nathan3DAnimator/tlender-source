// 3D text (plan item I28; Blender's Text object, Cinema 4D's Text spline + Extrude): a curve object whose splines are
// the outlines of a text in a font of the system. The curve is flat and filled, so the curve's own Extrude and Bevel
// give the text its depth and its chamfer; everything else of a curve applies (materials, modifiers, Convert to Mesh).
// The text's data (TextData) lives on the Curve; a curve without it is a plain curve, as before.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "curve.h"

#define TL_TEXT_LEN 1024
#define TL_TEXT_FONT_LEN 520

typedef enum TextAlign { TEXT_ALIGN_LEFT = 0, TEXT_ALIGN_CENTER, TEXT_ALIGN_RIGHT, TEXT_ALIGN_COUNT } TextAlign;

typedef struct TextData {
    char text[TL_TEXT_LEN];        // UTF-8; "\n" starts a new line
    char font[TL_TEXT_FONT_LEN];   // a .ttf / .otf file; "": the system's default (text3d_default_font)
    float size;                    // the height of the font's em square, scene units (1)
    float char_spacing;            // multiplies each character's advance (1)
    float line_spacing;            // multiplies the line height (1)
    int align;                     // TextAlign
} TextData;

void text3d_defaults(TextData* td);
// The system's font used when TextData.font is empty ("" when none was found).
const char* text3d_default_font(void);
// The curve becomes a text: it gets (a copy of) td, 2D with both sides filled, and its splines are built. False with
// the reason (msgid) when the font cannot be read; the curve is left as it was.
bool text3d_set(Curve* cu, const TextData* td, char* err, size_t err_cap);
// Builds the splines again from cu->text (after its text, font or sizes changed). False as above.
bool text3d_rebuild(Curve* cu, char* err, size_t err_cap);
// The text's size as built: width and height of its outlines' box (0 for an empty text).
void text3d_bounds(const Curve* cu, float* width, float* height);
// The text's lines of the .tlend ("ct" settings, "ctf" font, "ctn" + one "ctl" per line of the text) and their reader
// (line: the "ct" line already read; next reads the following lines). The splines are saved with the curve as always.
void text3d_write(FILE* f, const TextData* td);
bool text3d_read(TextData* td, const char* line, bool (*next)(void* user, char* out, size_t cap), void* user);
