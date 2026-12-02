#include "icons_raster.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

// Drawing program opcodes. Coordinates are on a 16x16 grid with y pointing down; angles are in
// degrees, 0 = +x and growing clockwise on screen. Shapes paint until ER switches to erasing.
enum {
    OP_END = 0,
    OP_W,     // stroke width
    OP_A,     // paint opacity (secondary parts of an icon)
    OP_LINE,  // x0 y0 x1 y1
    OP_PLINE, // n, n points: open polyline
    OP_PGON,  // n, n points: closed outline
    OP_PFILL, // n, n points: filled polygon (even-odd)
    OP_CIRC,  // cx cy r: outline
    OP_DISC,  // cx cy r: filled
    OP_ARC,   // cx cy r a0 a1: outline from a0 to a1 (a1 > a0)
    OP_RECT,  // x0 y0 x1 y1 rounding: outline
    OP_RECTF, // x0 y0 x1 y1 rounding: filled
    OP_ELL,   // cx cy rx ry: ellipse outline
    OP_ERASE, // following shapes clear coverage
    OP_PAINT, // following shapes paint again
    OP_HI,    // following shapes go to the accent layer (the element a modeling tool acts on, drawn orange)
    OP_LO,    // following shapes go back to the base layer (tinted by whoever draws the icon)
};

#define END OP_END
#define W(w) OP_W, (w)
#define A(a) OP_A, (a)
#define L(x0, y0, x1, y1) OP_LINE, (x0), (y0), (x1), (y1)
#define PL(n, ...) OP_PLINE, (n), __VA_ARGS__
#define PG(n, ...) OP_PGON, (n), __VA_ARGS__
#define PF(n, ...) OP_PFILL, (n), __VA_ARGS__
#define C(x, y, r) OP_CIRC, (x), (y), (r)
#define D(x, y, r) OP_DISC, (x), (y), (r)
#define AR(x, y, r, a0, a1) OP_ARC, (x), (y), (r), (a0), (a1)
#define R(x0, y0, x1, y1, rr) OP_RECT, (x0), (y0), (x1), (y1), (rr)
#define RF(x0, y0, x1, y1, rr) OP_RECTF, (x0), (y0), (x1), (y1), (rr)
#define E(x, y, rx, ry) OP_ELL, (x), (y), (rx), (ry)
#define ER OP_ERASE
#define PA OP_PAINT
#define HI OP_HI
#define LO OP_LO

static const float I_NONE[] = { END };
static const float I_TLENDER[] = { D(8, 8, 7), ER, RF(4.2f, 4.2f, 11.8f, 6.4f, 0.4f), RF(6.9f, 4.2f, 9.1f, 12.4f, 0.4f), END };
static const float I_DISCLOSURE_RIGHT[] = { PF(3, 5.5f, 3.5f, 11.5f, 8.0f, 5.5f, 12.5f), END };
static const float I_DISCLOSURE_DOWN[] = { PF(3, 3.5f, 5.5f, 12.5f, 5.5f, 8.0f, 11.5f), END };
static const float I_DROPDOWN[] = { W(1.5f), PL(3, 4.5f, 6.5f, 8.0f, 10.0f, 11.5f, 6.5f), END };
static const float I_CHECK[] = { W(1.9f), PL(3, 3.0f, 8.5f, 6.5f, 12.0f, 13.0f, 4.5f), END };
static const float I_CLOSE[] = { W(1.6f), L(4, 4, 12, 12), L(12, 4, 4, 12), END };
static const float I_ADD[] = { W(1.6f), L(8, 2.5f, 8, 13.5f), L(2.5f, 8, 13.5f, 8), END };
static const float I_TRASH[] = { W(1.3f), R(4, 4.5f, 12, 14.5f, 1.2f), L(2.5f, 4.0f, 13.5f, 4.0f), L(6.2f, 2.0f, 9.8f, 2.0f),
                                 L(6.6f, 7, 6.6f, 12), L(9.4f, 7, 9.4f, 12), END };
static const float I_DUPLICATE[] = { W(1.3f), R(5.5f, 1.5f, 14.5f, 10.5f, 1.2f), ER, RF(1, 4.8f, 11.2f, 15, 1.5f), PA,
                                     R(1.5f, 5.5f, 10.5f, 14.5f, 1.2f), END };
static const float I_UNDO[] = { W(1.5f), AR(8.5f, 9.5f, 4.5f, 180, 400), PF(3, 1.6f, 8.4f, 6.4f, 8.4f, 4.0f, 12.2f), END };
static const float I_REDO[] = { W(1.5f), AR(7.5f, 9.5f, 4.5f, 140, 360), PF(3, 9.6f, 8.4f, 14.4f, 8.4f, 12.0f, 12.2f), END };
static const float I_FILE_NEW[] = { W(1.3f), PG(5, 3.0f, 1.5f, 9.5f, 1.5f, 13.0f, 5.0f, 13.0f, 14.5f, 3.0f, 14.5f),
                                    PL(3, 9.5f, 1.5f, 9.5f, 5.0f, 13.0f, 5.0f), END };
static const float I_FILE_OPEN[] = { W(1.3f), PG(6, 1.5f, 3.0f, 6.0f, 3.0f, 7.5f, 4.8f, 14.5f, 4.8f, 14.5f, 13.0f, 1.5f, 13.0f),
                                     L(1.5f, 7.0f, 14.5f, 7.0f), END };
static const float I_FILE_SAVE[] = { W(1.3f), PG(5, 2.0f, 2.0f, 11.5f, 2.0f, 14.0f, 4.5f, 14.0f, 14.0f, 2.0f, 14.0f),
                                     R(5.0f, 2.0f, 10.5f, 6.0f, 0.3f), R(4.5f, 9.0f, 11.5f, 14.0f, 0.5f), END };
static const float I_QUIT[] = { W(1.6f), AR(8, 8.8f, 5.2f, 300, 600), L(8, 1.5f, 8, 8), END };
static const float I_PREFERENCES[] = { D(8, 8, 4.9f), RF(7.0f, 1.3f, 9.0f, 14.7f, 0.5f), RF(1.3f, 7.0f, 14.7f, 9.0f, 0.5f),
                                       PF(4, 2.69f, 4.11f, 4.11f, 2.69f, 13.31f, 11.89f, 11.89f, 13.31f),
                                       PF(4, 13.31f, 4.11f, 11.89f, 2.69f, 2.69f, 11.89f, 4.11f, 13.31f), ER, D(8, 8, 2.1f), END };
static const float I_RENDER[] = { W(1.3f), R(1.5f, 4.5f, 14.5f, 13.5f, 1.5f), R(5.0f, 2.2f, 9.0f, 4.5f, 0.4f),
                                  C(8, 9.0f, 2.7f), D(12.0f, 6.7f, 0.8f), END };
static const float I_OUTPUT[] = { W(1.3f), R(1.5f, 6.0f, 14.5f, 11.5f, 1.0f), ER, RF(3.4f, 8.8f, 12.6f, 15.5f, 0), PA,
                                  R(4.0f, 9.5f, 12.0f, 14.5f, 0.4f), R(4.0f, 1.5f, 12.0f, 6.0f, 0.4f), D(12.3f, 7.9f, 0.7f), END };
static const float I_SCENE[] = { W(1.3f), PG(3, 5.0f, 2.0f, 9.2f, 13.5f, 0.8f, 13.5f), ER, D(11.3f, 9.8f, 3.9f), PA,
                                 C(11.3f, 9.8f, 3.1f), END };
static const float I_WORLD[] = { W(1.2f), C(8, 8, 6.3f), E(8, 8, 2.7f, 6.3f), L(1.7f, 8, 14.3f, 8), L(2.7f, 4.8f, 13.3f, 4.8f),
                                 L(2.7f, 11.2f, 13.3f, 11.2f), END };
static const float I_OBJECT[] = { W(1.3f), PG(6, 8.0f, 1.5f, 14.0f, 4.75f, 14.0f, 11.25f, 8.0f, 14.5f, 2.0f, 11.25f, 2.0f, 4.75f),
                                  PL(3, 2.0f, 4.75f, 8.0f, 8.0f, 14.0f, 4.75f), L(8, 8, 8, 14.5f), END };
static const float I_MODIFIER[] = { D(11.0f, 5.0f, 3.6f), ER, D(12.9f, 3.1f, 2.0f), PA, W(2.6f), L(3.3f, 12.7f, 9.3f, 6.7f), END };
static const float I_MESH[] = { W(1.2f), PG(3, 8.0f, 2.6f, 13.4f, 12.6f, 2.6f, 12.6f), D(8.0f, 2.6f, 1.7f), D(13.4f, 12.6f, 1.7f),
                                D(2.6f, 12.6f, 1.7f), END };
static const float I_CAMERA[] = { W(1.3f), R(1.5f, 6.0f, 10.5f, 13.0f, 1.0f), PG(3, 10.5f, 9.5f, 14.5f, 6.5f, 14.5f, 12.5f),
                                  C(3.9f, 3.4f, 1.8f), C(8.0f, 3.4f, 1.8f), END };
static const float I_LIGHT[] = { D(8, 8, 2.7f), W(1.3f), L(8, 1.2f, 8, 3.8f), L(8, 12.2f, 8, 14.8f), L(1.2f, 8, 3.8f, 8),
                                 L(12.2f, 8, 14.8f, 8), L(3.2f, 3.2f, 5.0f, 5.0f), L(11.0f, 11.0f, 12.8f, 12.8f),
                                 L(12.8f, 3.2f, 11.0f, 5.0f), L(3.2f, 12.8f, 5.0f, 11.0f), END };
static const float I_COLLECTION[] = { W(1.3f), R(1.5f, 3.5f, 14.5f, 13.0f, 1.2f), L(1.5f, 6.6f, 14.5f, 6.6f), L(6.5f, 9.3f, 9.5f, 9.3f),
                                      END };
static const float I_EYE_OPEN[] = { W(1.3f), AR(8, 14.0f, 9.0f, 221.8f, 318.2f), AR(8, 2.0f, 9.0f, 41.8f, 138.2f), D(8, 8, 2.4f),
                                    END };
static const float I_EYE_CLOSED[] = { W(1.3f), AR(8, 0.5f, 9.4f, 41.8f, 138.2f), L(8, 9.9f, 8, 12.6f), L(4.6f, 9.2f, 3.4f, 11.6f),
                                      L(11.4f, 9.2f, 12.6f, 11.6f), END };
static const float I_CURSOR[] = { PF(7, 4.0f, 1.5f, 4.0f, 13.5f, 7.0f, 10.7f, 9.1f, 14.8f, 11.0f, 13.9f, 8.9f, 9.9f, 12.8f, 9.9f), END };
static const float I_PLAY[] = { PF(3, 4.5f, 2.5f, 13.0f, 8.0f, 4.5f, 13.5f), END };
static const float I_PAUSE[] = { RF(4.0f, 3.0f, 7.0f, 13.0f, 0.5f), RF(9.0f, 3.0f, 12.0f, 13.0f, 0.5f), END };
static const float I_JUMP_START[] = { RF(2.5f, 3.0f, 4.6f, 13.0f, 0.3f), PF(3, 13.5f, 3.0f, 13.5f, 13.0f, 5.5f, 8.0f), END };
static const float I_JUMP_END[] = { RF(11.4f, 3.0f, 13.5f, 13.0f, 0.3f), PF(3, 2.5f, 3.0f, 2.5f, 13.0f, 10.5f, 8.0f), END };
static const float I_PREV_KEY[] = { PF(4, 10.0f, 4.0f, 14.0f, 8.0f, 10.0f, 12.0f, 6.0f, 8.0f), PF(3, 5.6f, 4.5f, 5.6f, 11.5f, 1.6f, 8.0f),
                                    END };
static const float I_NEXT_KEY[] = { PF(4, 6.0f, 4.0f, 10.0f, 8.0f, 6.0f, 12.0f, 2.0f, 8.0f), PF(3, 10.4f, 4.5f, 10.4f, 11.5f, 14.4f, 8.0f),
                                    END };
static const float I_REC[] = { D(8, 8, 5.2f), END };
static const float I_KEYFRAME[] = { W(1.4f), PG(4, 8.0f, 2.0f, 14.0f, 8.0f, 8.0f, 14.0f, 2.0f, 8.0f), END };
static const float I_KEYFRAME_FILLED[] = { PF(4, 8.0f, 1.5f, 14.5f, 8.0f, 8.0f, 14.5f, 1.5f, 8.0f), END };
static const float I_EDIT_MODE[] = { W(1.1f), PG(6, 8.0f, 2.0f, 13.6f, 5.0f, 13.6f, 11.0f, 8.0f, 14.0f, 2.4f, 11.0f, 2.4f, 5.0f),
                                     PL(3, 2.4f, 5.0f, 8.0f, 8.0f, 13.6f, 5.0f), L(8, 8, 8, 14), D(8.0f, 2.0f, 1.6f), D(13.6f, 5.0f, 1.6f),
                                     D(13.6f, 11.0f, 1.6f), D(8.0f, 14.0f, 1.6f), D(2.4f, 11.0f, 1.6f), D(2.4f, 5.0f, 1.6f), D(8, 8, 1.6f),
                                     END };
static const float I_TOOL_SELECT[] = { W(1.2f), L(1.5f, 1.5f, 3.8f, 1.5f), L(6.0f, 1.5f, 8.3f, 1.5f), L(10.5f, 1.5f, 11.5f, 1.5f),
                                       L(1.5f, 1.5f, 1.5f, 3.8f), L(1.5f, 6.0f, 1.5f, 8.3f), L(1.5f, 10.5f, 1.5f, 11.5f),
                                       L(1.5f, 11.5f, 3.8f, 11.5f), L(11.5f, 1.5f, 11.5f, 3.8f),
                                       PF(7, 7.5f, 6.5f, 7.5f, 15.3f, 9.7f, 13.3f, 11.1f, 15.8f, 12.5f, 15.1f, 11.1f, 12.5f, 14.2f, 12.5f),
                                       END };
static const float I_TOOL_MOVE[] = { W(1.3f), L(8, 3, 8, 13), L(3, 8, 13, 8), PF(3, 8.0f, 0.8f, 10.4f, 3.8f, 5.6f, 3.8f),
                                     PF(3, 8.0f, 15.2f, 5.6f, 12.2f, 10.4f, 12.2f), PF(3, 0.8f, 8.0f, 3.8f, 5.6f, 3.8f, 10.4f),
                                     PF(3, 15.2f, 8.0f, 12.2f, 10.4f, 12.2f, 5.6f), END };
static const float I_TOOL_ROTATE[] = { W(1.5f), AR(8, 8, 5.6f, 300, 590), PF(3, 7.2f, 1.9f, 6.2f, 5.1f, 3.6f, 1.6f), D(8, 8, 1.1f),
                                       END };
static const float I_TOOL_SCALE[] = { W(1.3f), R(1.5f, 6.5f, 9.5f, 14.5f, 0.6f), L(6.5f, 9.5f, 12.6f, 3.4f),
                                      PF(3, 14.6f, 1.4f, 14.6f, 6.8f, 9.2f, 1.4f), END };
static const float I_TOOL_TRANSFORM[] = { W(1.2f), C(8, 8, 4.4f), L(8, 2.6f, 8, 13.4f), L(2.6f, 8, 13.4f, 8),
                                          PF(3, 8.0f, 0.6f, 10.0f, 3.2f, 6.0f, 3.2f), PF(3, 15.4f, 8.0f, 12.8f, 10.0f, 12.8f, 6.0f),
                                          RF(0.6f, 6.4f, 3.8f, 9.6f, 0.3f), RF(6.4f, 12.2f, 9.6f, 15.4f, 0.3f), END };
static const float I_ZOOM[] = { W(1.5f), C(6.5f, 6.5f, 4.6f), W(2.4f), L(10.0f, 10.0f, 14.3f, 14.3f), END };
static const float I_HAND[] = { RF(4.0f, 7.0f, 12.6f, 14.6f, 2.6f), RF(4.0f, 3.4f, 5.9f, 9.5f, 0.95f), RF(6.4f, 1.8f, 8.3f, 9.5f, 0.95f),
                                RF(8.8f, 2.4f, 10.7f, 9.5f, 0.95f), RF(11.0f, 4.0f, 12.6f, 9.5f, 0.8f),
                                PF(4, 4.5f, 10.5f, 1.3f, 7.6f, 2.4f, 6.5f, 5.6f, 8.8f), END };
static const float I_GRID[] = { W(1.2f), R(2, 2, 14, 14, 0.5f), L(6, 2, 6, 14), L(10, 2, 10, 14), L(2, 6, 14, 6), L(2, 10, 14, 10), END };
static const float I_PERSPECTIVE[] = { W(1.2f), PG(4, 5.0f, 3.0f, 11.0f, 3.0f, 15.0f, 13.0f, 1.0f, 13.0f), L(8, 3, 8, 13),
                                       L(3, 8, 13, 8), END };
static const float I_XRAY[] = { W(1.3f), A(0.5f), RF(5.5f, 5.5f, 14.5f, 14.5f, 1.2f), A(1), R(1.5f, 1.5f, 10.5f, 10.5f, 1.2f), END };
static const float I_SHADING_SOLID[] = { D(8, 8, 6.4f), END };
static const float I_SHADING_WIRE[] = { W(1.2f), C(8, 8, 6.3f), E(8, 8, 2.8f, 6.3f), E(8, 8, 6.3f, 2.8f), END };
static const float I_SHADING_MATERIAL[] = { D(8, 8, 6.4f), ER, RF(8, 0, 16, 8, 0), RF(0, 8, 8, 16, 0), PA, W(1.2f), C(8, 8, 5.8f), END };
static const float I_SHADING_RENDERED[] = { D(8, 8, 6.4f), ER, D(5.8f, 5.8f, 1.9f), END };
static const float I_EDITOR_OUTLINER[] = { W(1.4f), L(5.5f, 3.5f, 14.5f, 3.5f), L(7.5f, 8.0f, 14.5f, 8.0f), L(7.5f, 12.5f, 14.5f, 12.5f),
                                           D(2.6f, 3.5f, 1.3f), D(4.6f, 8.0f, 1.3f), D(4.6f, 12.5f, 1.3f), END };
static const float I_EDITOR_PROPERTIES[] = { W(1.3f), R(1.5f, 1.5f, 14.5f, 14.5f, 1.8f), L(4.5f, 5.5f, 11.5f, 5.5f), D(6.8f, 5.5f, 1.6f),
                                             L(4.5f, 10.5f, 11.5f, 10.5f), D(9.8f, 10.5f, 1.6f), END };
static const float I_EDITOR_NODE[] = { W(1.3f), R(1.5f, 2.0f, 7.0f, 7.5f, 1.0f), R(9.0f, 8.5f, 14.5f, 14.0f, 1.0f),
                                       PL(4, 7.0f, 4.75f, 8.0f, 4.75f, 8.0f, 11.25f, 9.0f, 11.25f), END };
static const float I_EDITOR_IMAGE[] = { W(1.3f), R(1.5f, 2.5f, 14.5f, 13.5f, 1.0f), PF(3, 3.0f, 12.0f, 6.8f, 6.8f, 10.2f, 12.0f),
                                        PF(3, 8.2f, 12.0f, 11.0f, 8.6f, 13.6f, 12.0f), D(11.2f, 5.5f, 1.3f), END };
static const float I_MONITOR[] = { W(1.3f), R(1.5f, 2.0f, 14.5f, 11.0f, 1.0f), L(8, 11, 8, 13.6f), L(4.5f, 14.0f, 11.5f, 14.0f), END };
static const float I_WINDOW[] = { W(1.3f), R(1.5f, 2.0f, 14.5f, 14.0f, 1.2f), RF(1.5f, 2.0f, 14.5f, 5.2f, 1.0f), END };
static const float I_KEYBOARD[] = { W(1.3f), R(1.0f, 3.5f, 15.0f, 12.5f, 1.2f), RF(3.0f, 5.7f, 4.6f, 7.3f, 0.3f), RF(5.6f, 5.7f, 7.2f, 7.3f, 0.3f),
                                    RF(8.8f, 5.7f, 10.4f, 7.3f, 0.3f), RF(11.4f, 5.7f, 13.0f, 7.3f, 0.3f), W(1.5f), L(5.0f, 10.0f, 11.0f, 10.0f),
                                    END };
static const float I_MOUSE[] = { W(1.3f), R(4.0f, 1.5f, 12.0f, 14.5f, 4.0f), L(8, 1.5f, 8, 6.5f), L(4.0f, 6.5f, 12.0f, 6.5f), END };
static const float I_MOUSE_LMB[] = { RF(4.0f, 1.5f, 12.0f, 14.5f, 4.0f), ER, RF(8, 0, 16, 16, 0), RF(0, 6.5f, 16, 16, 0), PA, W(1.3f),
                                     R(4.0f, 1.5f, 12.0f, 14.5f, 4.0f), L(8, 1.5f, 8, 6.5f), L(4.0f, 6.5f, 12.0f, 6.5f), END };
static const float I_MOUSE_RMB[] = { RF(4.0f, 1.5f, 12.0f, 14.5f, 4.0f), ER, RF(0, 0, 8, 16, 0), RF(0, 6.5f, 16, 16, 0), PA, W(1.3f),
                                     R(4.0f, 1.5f, 12.0f, 14.5f, 4.0f), L(8, 1.5f, 8, 6.5f), L(4.0f, 6.5f, 12.0f, 6.5f), END };
static const float I_MOUSE_MMB[] = { W(1.3f), R(4.0f, 1.5f, 12.0f, 14.5f, 4.0f), L(4.0f, 6.5f, 12.0f, 6.5f), RF(6.9f, 2.6f, 9.1f, 6.0f, 1.0f),
                                     END };
static const float I_HELP[] = { W(1.6f), AR(8, 5.6f, 3.2f, 180, 400), L(10.4f, 7.7f, 8.0f, 9.6f), L(8.0f, 9.6f, 8.0f, 11.0f),
                                D(8.0f, 13.6f, 1.1f), END };
static const float I_INFO[] = { W(1.3f), C(8, 8, 6.4f), D(8, 4.8f, 1.0f), W(1.7f), L(8, 7.0f, 8, 11.8f), END };
static const float I_FILM[] = { W(1.3f), R(1.5f, 1.5f, 14.5f, 14.5f, 1.0f), L(4.5f, 1.5f, 4.5f, 14.5f), L(11.5f, 1.5f, 11.5f, 14.5f),
                                L(1.5f, 5.8f, 4.5f, 5.8f), L(1.5f, 10.2f, 4.5f, 10.2f), L(11.5f, 5.8f, 14.5f, 5.8f),
                                L(11.5f, 10.2f, 14.5f, 10.2f), END };
static const float I_STOP[] = { RF(3.5f, 3.5f, 12.5f, 12.5f, 1.0f), END };
static const float I_FULLSCREEN[] = { W(1.5f), PL(3, 2.0f, 6.0f, 2.0f, 2.0f, 6.0f, 2.0f), PL(3, 10.0f, 2.0f, 14.0f, 2.0f, 14.0f, 6.0f),
                                      PL(3, 14.0f, 10.0f, 14.0f, 14.0f, 10.0f, 14.0f), PL(3, 6.0f, 14.0f, 2.0f, 14.0f, 2.0f, 10.0f), END };
static const float I_WARNING[] = { W(1.3f), PG(3, 8.0f, 1.5f, 15.0f, 14.0f, 1.0f, 14.0f), W(1.7f), L(8, 6.0f, 8, 9.8f), D(8, 12.0f, 1.0f),
                                   END };
static const float I_LOOP[] = { W(1.5f), AR(8, 8, 5.5f, 20, 320), PF(3, 14.6f, 4.0f, 13.6f, 7.9f, 10.2f, 5.6f), END };
static const float I_MATERIAL[] = { D(8, 8, 6.4f), ER, D(8, 8, 5.2f), PA, A(0.9f), PF(3, 8.0f, 2.8f, 13.2f, 8.0f, 8.0f, 8.0f),
                                    PF(4, 2.8f, 8.0f, 8.0f, 8.0f, 8.0f, 13.2f, 4.3f, 11.7f), RF(8.0f, 2.8f, 9.8f, 8.0f, 0), END };
static const float I_PALETTE[] = { D(8, 8, 6.6f), ER, D(10.3f, 11.0f, 1.6f), D(5.0f, 6.5f, 1.2f), D(8.5f, 4.5f, 1.2f),
                                   D(11.8f, 6.8f, 1.2f), D(5.4f, 10.4f, 1.2f), END };
static const float I_VIEW_SELECTED[] = { W(1.5f), PL(3, 2.0f, 5.5f, 2.0f, 2.0f, 5.5f, 2.0f), PL(3, 10.5f, 2.0f, 14.0f, 2.0f, 14.0f, 5.5f),
                                         PL(3, 14.0f, 10.5f, 14.0f, 14.0f, 10.5f, 14.0f), PL(3, 5.5f, 14.0f, 2.0f, 14.0f, 2.0f, 10.5f),
                                         D(8, 8, 2.6f), END };
// An octahedral bone from its head (bottom left) to its tail, outlined (armature) or filled (bone).
static const float I_ARMATURE[] = { W(1.3f), PG(4, 3.0f, 13.0f, 4.4f, 8.2f, 13.0f, 3.0f, 7.8f, 11.6f), D(3.0f, 13.0f, 1.9f),
                                    D(13.0f, 3.0f, 1.5f), END };
static const float I_BONE[] = { PF(4, 3.0f, 13.0f, 4.4f, 8.2f, 13.0f, 3.0f, 7.8f, 11.6f), D(3.0f, 13.0f, 1.9f),
                                D(13.0f, 3.0f, 1.5f), END };
static const float I_EMPTY[] = { W(1.4f), L(8, 1.5f, 8, 14.5f), L(1.5f, 8, 14.5f, 8), A(0.6f), L(3.4f, 12.6f, 12.6f, 3.4f), END };
static const float I_VGROUP[] = { W(1.2f), A(0.7f), PG(3, 8.0f, 2.6f, 13.4f, 12.6f, 2.6f, 12.6f), A(1.0f), D(8.0f, 2.6f, 2.1f),
                                  A(0.65f), D(13.4f, 12.6f, 2.1f), A(0.35f), D(2.6f, 12.6f, 2.1f), END };
// Shape keys (Blender's SHAPEKEY_DATA: a key shape over a bent grid), locks, pin and the list's move arrows.
static const float I_SHAPEKEY[] = { W(1.2f), A(0.55f), L(1.5f, 5.5f, 9.0f, 5.5f), L(1.5f, 10.0f, 9.0f, 10.0f), L(5.0f, 1.5f, 5.0f, 14.5f),
                                    A(1.0f), W(1.4f), PL(4, 1.5f, 14.5f, 6.0f, 12.5f, 10.5f, 7.0f, 14.5f, 1.5f), D(10.5f, 7.0f, 1.8f), END };
static const float I_LOCKED[] = { RF(3.0f, 7.0f, 13.0f, 14.5f, 1.2f), W(1.6f), AR(8.0f, 6.5f, 3.2f, 180, 360), L(4.8f, 6.5f, 4.8f, 7.5f),
                                  L(11.2f, 6.5f, 11.2f, 7.5f), ER, D(8.0f, 10.2f, 1.1f), RF(7.5f, 10.2f, 8.5f, 12.8f, 0.2f), END };
static const float I_UNLOCKED[] = { RF(3.0f, 7.0f, 13.0f, 14.5f, 1.2f), W(1.6f), AR(10.5f, 4.5f, 3.2f, 180, 360), L(13.7f, 4.5f, 13.7f, 6.0f),
                                    ER, D(8.0f, 10.2f, 1.1f), RF(7.5f, 10.2f, 8.5f, 12.8f, 0.2f), END };
static const float I_PIN[] = { PF(4, 5.0f, 2.0f, 11.0f, 2.0f, 10.0f, 7.5f, 6.0f, 7.5f), RF(3.5f, 7.5f, 12.5f, 9.3f, 0.6f), W(1.4f),
                               L(8.0f, 9.3f, 8.0f, 15.0f), END };
static const float I_TRIA_UP[] = { PF(3, 3.5f, 10.5f, 12.5f, 10.5f, 8.0f, 4.5f), END };
static const float I_TRIA_DOWN[] = { PF(3, 3.5f, 5.5f, 12.5f, 5.5f, 8.0f, 11.5f), END };
static const float I_POSE[] = { W(1.5f), C(8, 3.2f, 1.9f), L(8, 5.4f, 8, 10.0f), L(3.2f, 6.8f, 12.8f, 6.8f),
                                L(8, 10.0f, 4.6f, 14.6f), L(8, 10.0f, 11.4f, 14.6f), END };
static const float I_BRUSH[] = { W(1.9f), L(14.0f, 2.0f, 8.8f, 7.2f), PF(4, 8.0f, 6.4f, 9.6f, 8.0f, 5.4f, 14.4f, 1.6f, 14.4f),
                                 END };
// Animation editors and tools
static const float I_CONSTRAINT[] = { W(1.4f), C(4.5f, 11.5f, 2.6f), C(11.5f, 4.5f, 2.6f), L(6.4f, 9.6f, 9.6f, 6.4f), END };
// Curve: an S-shaped spline, one of its handles and the handle ends.
static const float I_CURVE[] = { W(1.4f), PL(7, 1.5f, 13.5f, 3.5f, 9.5f, 6.0f, 7.2f, 8.5f, 7.5f, 10.5f, 8.0f, 12.5f, 6.0f, 14.5f, 2.5f),
                                 A(0.7f), W(1.0f), L(3.0f, 4.0f, 11.0f, 11.0f), D(3.0f, 4.0f, 1.5f), D(11.0f, 11.0f, 1.5f), END };
// X symmetry (like Blender's mirror icon): a filled half and its outlined reflection across a dashed axis.
static const float I_MIRROR_X[] = { PF(3, 6.4f, 2.5f, 6.4f, 13.5f, 1.2f, 13.5f), W(1.3f),
                                    PG(3, 9.6f, 2.5f, 9.6f, 13.5f, 14.8f, 13.5f), W(1.1f), L(8, 1.0f, 8, 3.0f),
                                    L(8, 5.0f, 8, 7.0f), L(8, 9.0f, 8, 11.0f), L(8, 13.0f, 8, 15.0f), END };

// Import / export: a tray with an arrow going in (down) or coming out (up).
static const float I_IMPORT[] = { W(1.3f), PL(4, 1.8f, 9.0f, 1.8f, 14.2f, 14.2f, 14.2f, 14.2f, 9.0f), L(8, 1.5f, 8, 8.5f),
                                  PF(3, 4.6f, 7.2f, 11.4f, 7.2f, 8.0f, 11.4f), END };
static const float I_EXPORT[] = { W(1.3f), PL(4, 1.8f, 9.0f, 1.8f, 14.2f, 14.2f, 14.2f, 14.2f, 9.0f), L(8, 4.5f, 8, 11.5f),
                                  PF(3, 4.6f, 5.6f, 11.4f, 5.6f, 8.0f, 1.4f), END };
static const float I_STAR[] = { PF(10, 8.0f, 1.6f, 9.62f, 6.18f, 14.47f, 6.3f, 10.62f, 9.25f, 12.0f, 13.9f, 8.0f, 11.15f, 4.0f,
                                13.9f, 5.38f, 9.25f, 1.53f, 6.3f, 6.38f, 6.18f), END };

// Pivot points: the elements as dots, the pivot as a ring (the 3D Cursor pivot uses ICON_CURSOR).
static const float I_PIVOT_BOUNDS[] = { W(1.3f), PL(3, 2.0f, 5.5f, 2.0f, 2.0f, 5.5f, 2.0f), PL(3, 10.5f, 2.0f, 14.0f, 2.0f, 14.0f, 5.5f),
                                        PL(3, 14.0f, 10.5f, 14.0f, 14.0f, 10.5f, 14.0f), PL(3, 5.5f, 14.0f, 2.0f, 14.0f, 2.0f, 10.5f),
                                        D(8, 8, 1.9f), END };
static const float I_PIVOT_INDIVIDUAL[] = { W(1.1f), D(4.0f, 4.5f, 1.2f), C(4.0f, 4.5f, 2.7f), D(11.8f, 6.5f, 1.2f), C(11.8f, 6.5f, 2.7f),
                                            D(6.5f, 12.0f, 1.2f), C(6.5f, 12.0f, 2.7f), END };
static const float I_PIVOT_MEDIAN[] = { D(2.8f, 4.0f, 1.6f), D(13.2f, 5.0f, 1.6f), D(6.0f, 13.4f, 1.6f), W(1.3f), C(7.4f, 7.5f, 2.3f), END };
static const float I_PIVOT_ACTIVE[] = { A(0.55f), D(2.8f, 3.5f, 1.5f), D(13.2f, 12.8f, 1.5f), A(1), W(1.3f), C(8, 8, 3.6f), D(8, 8, 1.7f), END };
// Transform orientations: a globe, axes from a corner, a face with its normal, gimbal rings, two linked boxes.
static const float I_ORIENT_GLOBAL[] = { W(1.2f), C(8, 8, 6.4f), E(8, 8, 2.8f, 6.4f), L(1.6f, 8, 14.4f, 8), END };
static const float I_ORIENT_LOCAL[] = { W(1.4f), L(4.0f, 12.0f, 4.0f, 2.5f), L(4.0f, 12.0f, 13.5f, 12.0f), L(4.0f, 12.0f, 10.0f, 6.0f),
                                        D(4.0f, 12.0f, 1.7f), END };
static const float I_ORIENT_NORMAL[] = { W(1.2f), PG(4, 1.5f, 12.0f, 9.5f, 14.5f, 14.5f, 10.5f, 6.5f, 8.0f), W(1.4f), L(8.0f, 11.2f, 8.0f, 3.0f),
                                         PF(3, 5.6f, 4.6f, 10.4f, 4.6f, 8.0f, 1.0f), END };
static const float I_ORIENT_GIMBAL[] = { W(1.2f), C(8, 8, 6.3f), E(8, 8, 6.3f, 2.4f), E(8, 8, 2.4f, 6.3f), END };
static const float I_ORIENT_PARENT[] = { W(1.3f), R(1.5f, 1.5f, 7.5f, 7.5f, 1.0f), R(8.5f, 8.5f, 14.5f, 14.5f, 1.0f), L(6.0f, 7.5f, 9.5f, 8.5f),
                                         END };

// Viewport header: overlays (two overlapping circles) and gizmos (axes with arrowheads and a handle).
static const float I_OVERLAY[] = { W(1.3f), C(6.0f, 8.0f, 4.4f), A(0.6f), D(10.0f, 8.0f, 4.4f), END };
static const float I_GIZMO[] = { W(1.4f), L(3.5f, 12.5f, 3.5f, 4.0f), PF(3, 3.5f, 1.4f, 5.7f, 4.8f, 1.3f, 4.8f),
                                 L(3.5f, 12.5f, 12.0f, 12.5f), PF(3, 14.6f, 12.5f, 11.2f, 10.3f, 11.2f, 14.7f),
                                 L(3.5f, 12.5f, 9.0f, 7.0f), D(10.4f, 5.6f, 1.9f), END };

// Particles: a burst of dots; force field: rings around a point; physics: an orbit; wind: three gusts
static const float I_PARTICLES[] = { D(8, 8, 2.0f), D(3.0f, 4.0f, 1.3f), D(12.5f, 3.5f, 1.3f), D(13.5f, 11.0f, 1.3f), D(4.0f, 12.5f, 1.3f),
                                     D(8.0f, 2.0f, 1.0f), D(14.3f, 7.0f, 1.0f), D(8.5f, 14.0f, 1.0f), D(1.8f, 8.5f, 1.0f), END };
static const float I_FORCE_FIELD[] = { D(8, 8, 1.8f), W(1.2f), C(8, 8, 4.2f), W(1.0f), C(8, 8, 6.6f), END };
static const float I_PHYSICS[] = { D(8, 8, 2.2f), W(1.2f), E(8, 8, 6.5f, 3.0f), D(13.8f, 9.5f, 1.4f), END };
static const float I_WIND[] = { W(1.4f), L(1.5f, 5.0f, 11.0f, 5.0f), AR(11.0f, 3.2f, 1.8f, 270, 450), L(1.5f, 8.5f, 13.5f, 8.5f),
                                L(1.5f, 12.0f, 9.0f, 12.0f), AR(9.0f, 13.8f, 1.8f, -90, 90), END };

// The NLA editor's icon (the strips of quads that were the retopology Strips icon before the two-tone modeling icons).

// Sculpt Mode: the brushes as a profile of the surface they leave (the ground at y = 12), the tools and the mode
static const float I_SC_SCULPT[] = { W(1.3f), C(6.5f, 9.5f, 5.0f), A(0.5f), AR(6.5f, 9.5f, 3.0f, 200, 280), A(1), W(1.6f),
                                     L(10.0f, 6.0f, 14.5f, 1.5f), D(10.0f, 6.0f, 1.3f), END };
static const float I_SC_DRAW[] = { W(1.4f), PL(7, 1.0f, 12.0f, 4.0f, 12.0f, 5.5f, 8.5f, 8.0f, 5.5f, 10.5f, 8.5f, 12.0f, 12.0f, 15.0f, 12.0f),
                                   A(0.45f), W(1.0f), L(1.0f, 14.5f, 15.0f, 14.5f), END };
static const float I_SC_DRAW_SHARP[] = { W(1.4f), PL(5, 1.0f, 12.0f, 6.0f, 12.0f, 8.0f, 3.5f, 10.0f, 12.0f, 15.0f, 12.0f), A(0.45f),
                                         W(1.0f), L(1.0f, 14.5f, 15.0f, 14.5f), END };
static const float I_SC_CLAY[] = { W(1.3f), L(1.0f, 12.0f, 15.0f, 12.0f), RF(3.5f, 7.0f, 12.5f, 11.0f, 1.8f), A(0.45f),
                                   R(2.5f, 4.0f, 13.5f, 7.0f, 1.5f), END };
static const float I_SC_CLAY_STRIPS[] = { W(1.2f), L(1.0f, 12.5f, 15.0f, 12.5f), R(2.5f, 5.0f, 13.5f, 10.5f, 0.6f),
                                          L(6.2f, 5.0f, 6.2f, 10.5f), L(9.8f, 5.0f, 9.8f, 10.5f), END };
static const float I_SC_CLAY_THUMB[] = { W(1.3f), L(1.0f, 12.5f, 15.0f, 12.5f), E(8.0f, 9.0f, 5.5f, 2.6f), A(0.5f),
                                         AR(8.0f, 9.0f, 3.0f, 200, 340), END };
static const float I_SC_LAYER[] = { W(1.4f), PL(6, 1.0f, 12.0f, 3.5f, 12.0f, 3.5f, 6.5f, 12.5f, 6.5f, 12.5f, 12.0f, 15.0f, 12.0f),
                                    A(0.45f), W(1.0f), L(3.5f, 9.3f, 12.5f, 9.3f), END };
static const float I_SC_INFLATE[] = { W(1.3f), C(8, 8, 3.8f), W(1.2f), L(8.0f, 0.8f, 8.0f, 2.8f), L(8.0f, 13.2f, 8.0f, 15.2f),
                                      L(0.8f, 8.0f, 2.8f, 8.0f), L(13.2f, 8.0f, 15.2f, 8.0f), A(0.6f), L(3.0f, 3.0f, 4.4f, 4.4f),
                                      L(13.0f, 3.0f, 11.6f, 4.4f), L(3.0f, 13.0f, 4.4f, 11.6f), L(13.0f, 13.0f, 11.6f, 11.6f), END };
static const float I_SC_BLOB[] = { W(1.3f), L(1.0f, 12.5f, 15.0f, 12.5f), A(0.5f), D(8.0f, 8.0f, 4.5f), A(1), C(8.0f, 8.0f, 4.5f), END };
static const float I_SC_CREASE[] = { W(1.4f), PL(5, 1.0f, 6.0f, 6.0f, 6.0f, 8.0f, 13.5f, 10.0f, 6.0f, 15.0f, 6.0f), A(0.45f),
                                     W(1.0f), L(2.0f, 3.0f, 6.0f, 3.0f), L(10.0f, 3.0f, 14.0f, 3.0f), END };
static const float I_SC_SMOOTH[] = { A(0.45f), W(1.1f), PL(7, 1.0f, 8.5f, 3.3f, 5.5f, 5.6f, 9.5f, 8.0f, 5.5f, 10.4f, 9.5f, 12.7f, 5.5f, 15.0f, 8.5f),
                                     A(1), W(1.6f), PL(3, 1.0f, 12.0f, 8.0f, 10.8f, 15.0f, 12.0f), END };
static const float I_SC_FLATTEN[] = { W(1.6f), L(1.0f, 10.0f, 15.0f, 10.0f), A(0.45f), W(1.1f),
                                      PL(5, 1.0f, 13.0f, 4.0f, 8.0f, 8.0f, 5.0f, 12.0f, 8.0f, 15.0f, 13.0f), END };
static const float I_SC_FILL[] = { W(1.4f), PL(5, 1.0f, 5.0f, 4.0f, 9.5f, 8.0f, 12.5f, 12.0f, 9.5f, 15.0f, 5.0f), A(0.5f),
                                   PF(5, 3.0f, 8.0f, 13.0f, 8.0f, 12.0f, 9.5f, 8.0f, 12.5f, 4.0f, 9.5f), END };
static const float I_SC_SCRAPE[] = { W(1.4f), PL(6, 1.0f, 12.0f, 3.5f, 7.0f, 5.5f, 5.0f, 10.5f, 5.0f, 12.5f, 7.0f, 15.0f, 12.0f), A(0.45f),
                                     W(1.0f), PL(3, 5.5f, 5.0f, 8.0f, 2.0f, 10.5f, 5.0f), END };
static const float I_SC_MULTIPLANE[] = { W(1.4f), PL(5, 1.0f, 12.0f, 5.5f, 5.5f, 8.0f, 4.0f, 10.5f, 5.5f, 15.0f, 12.0f), A(0.45f),
                                         W(1.0f), L(8.0f, 4.0f, 8.0f, 12.0f), END };
static const float I_SC_PINCH[] = { W(1.3f), L(1.0f, 8.0f, 5.5f, 8.0f), PF(3, 7.0f, 8.0f, 4.6f, 6.2f, 4.6f, 9.8f),
                                    L(15.0f, 8.0f, 10.5f, 8.0f), PF(3, 9.0f, 8.0f, 11.4f, 6.2f, 11.4f, 9.8f), A(0.45f),
                                    L(8.0f, 2.0f, 8.0f, 14.0f), END };
static const float I_SC_ELASTIC[] = { W(1.2f), C(8, 8, 6.0f), A(0.5f), C(8, 8, 3.2f), A(1), W(1.4f), L(8.0f, 8.0f, 13.0f, 3.0f),
                                      PF(3, 14.2f, 1.8f, 10.6f, 2.8f, 13.2f, 5.4f), END };
static const float I_SC_SNAKE_HOOK[] = { W(1.4f), PL(6, 1.0f, 13.0f, 4.5f, 12.5f, 7.0f, 10.0f, 8.5f, 6.5f, 11.0f, 3.5f, 14.5f, 2.5f),
                                         A(0.45f), W(1.0f), L(1.0f, 15.0f, 15.0f, 15.0f), END };
static const float I_SC_THUMB[] = { W(1.3f), L(1.0f, 12.5f, 15.0f, 12.5f), E(8.0f, 9.5f, 6.0f, 2.2f), W(1.2f),
                                    L(9.0f, 5.0f, 14.0f, 5.0f), PF(3, 15.2f, 5.0f, 12.8f, 3.5f, 12.8f, 6.5f), END };
static const float I_SC_NUDGE[] = { W(1.4f), PL(4, 1.0f, 12.0f, 7.0f, 12.0f, 10.0f, 8.0f, 15.0f, 12.0f), W(1.2f),
                                    L(3.0f, 5.0f, 11.0f, 5.0f), PF(3, 13.0f, 5.0f, 10.4f, 3.4f, 10.4f, 6.6f), END };
static const float I_SC_SLIDE_RELAX[] = { W(1.1f), R(1.5f, 2.5f, 14.5f, 13.5f, 0.6f), L(6.0f, 2.5f, 4.5f, 13.5f),
                                          L(10.0f, 2.5f, 11.5f, 13.5f), L(1.5f, 8.0f, 14.5f, 8.0f), END };
static const float I_SC_BOUNDARY[] = { W(1.4f), PL(4, 2.0f, 14.0f, 2.0f, 2.5f, 14.0f, 2.5f, 14.0f, 6.0f), A(0.45f), W(1.0f),
                                       L(5.5f, 14.0f, 5.5f, 6.0f), L(9.0f, 14.0f, 9.0f, 6.0f), L(2.0f, 10.0f, 14.0f, 10.0f), END };
static const float I_SC_CLOTH[] = { W(1.3f), PL(5, 2.0f, 3.0f, 5.0f, 2.0f, 8.0f, 3.0f, 11.0f, 2.0f, 14.0f, 3.0f),
                                    PL(5, 2.0f, 3.0f, 3.0f, 9.0f, 2.0f, 14.0f, 5.0f, 13.0f, 8.0f, 14.0f),
                                    PL(5, 14.0f, 3.0f, 13.0f, 9.0f, 14.0f, 14.0f, 11.0f, 13.0f, 8.0f, 14.0f), A(0.45f),
                                    L(8.0f, 3.0f, 8.0f, 14.0f), END };
static const float I_SC_SIMPLIFY[] = { W(1.2f), PG(3, 8.0f, 2.0f, 14.5f, 14.0f, 1.5f, 14.0f), A(0.45f), L(8.0f, 2.0f, 8.0f, 14.0f),
                                       L(4.8f, 8.0f, 11.2f, 8.0f), END };
static const float I_SC_MASK[] = { W(1.3f), C(8, 8, 6.0f), D(8, 8, 6.0f), ER, RF(8.0f, 0.0f, 16.0f, 16.0f, 0.0f), PA, W(1.3f),
                                   C(8, 8, 6.0f), END };
static const float I_SC_FACE_SETS[] = { RF(1.5f, 1.5f, 7.3f, 7.3f, 0.8f), A(0.6f), RF(8.7f, 1.5f, 14.5f, 7.3f, 0.8f), A(0.35f),
                                        RF(1.5f, 8.7f, 7.3f, 14.5f, 0.8f), A(0.8f), RF(8.7f, 8.7f, 14.5f, 14.5f, 0.8f), END };
static const float I_SC_DISP_ERASER[] = { W(1.3f), L(1.0f, 13.0f, 15.0f, 13.0f), PG(4, 4.0f, 11.0f, 9.5f, 3.0f, 13.5f, 6.0f, 8.0f, 11.0f),
                                          A(0.5f), PF(4, 4.0f, 11.0f, 6.5f, 7.0f, 10.0f, 9.5f, 8.0f, 11.0f), END };
static const float I_SC_DISP_SMEAR[] = { W(1.3f), L(1.0f, 12.5f, 15.0f, 12.5f), A(0.35f), L(2.0f, 8.0f, 8.0f, 8.0f), A(0.6f),
                                         L(4.0f, 8.0f, 10.0f, 8.0f), A(1), D(12.0f, 8.0f, 2.2f), END };
static const float I_SC_TOPOLOGY[] = { W(1.1f), L(1.5f, 4.0f, 14.5f, 4.0f), L(1.5f, 8.0f, 14.5f, 8.0f), L(1.5f, 12.0f, 14.5f, 12.0f),
                                       L(4.0f, 1.5f, 4.0f, 14.5f), L(12.0f, 1.5f, 12.0f, 14.5f), W(1.8f), PL(3, 8.0f, 1.5f, 9.5f, 8.0f, 8.0f, 14.5f),
                                       END };
static const float I_SC_BOX[] = { W(1.2f), R(1.5f, 3.0f, 14.5f, 13.0f, 0.4f), A(0.45f), RF(1.5f, 3.0f, 8.0f, 13.0f, 0.4f), END };
static const float I_SC_LASSO[] = { W(1.3f), PG(7, 2.0f, 6.0f, 5.0f, 2.0f, 11.0f, 2.5f, 14.0f, 6.5f, 12.0f, 12.0f, 6.5f, 13.0f, 3.0f, 10.5f),
                                    A(0.45f), PF(5, 2.0f, 6.0f, 5.0f, 2.0f, 8.0f, 2.2f, 8.0f, 12.8f, 3.0f, 10.5f), END };
static const float I_SC_HIDE[] = { W(1.2f), R(1.5f, 3.0f, 14.5f, 13.0f, 0.4f), W(1.3f), E(8.0f, 8.0f, 4.0f, 2.4f), D(8.0f, 8.0f, 1.2f),
                                   L(4.0f, 12.0f, 12.0f, 4.0f), END };
static const float I_SC_TRIM[] = { W(1.2f), R(1.5f, 3.0f, 10.5f, 13.0f, 0.4f), PF(4, 9.0f, 14.5f, 13.5f, 5.5f, 15.0f, 7.0f, 10.5f, 15.0f),
                                   A(0.45f), RF(1.5f, 3.0f, 10.5f, 13.0f, 0.4f), END };
static const float I_SC_LINE[] = { W(1.6f), L(1.5f, 13.5f, 14.5f, 2.5f), A(0.45f), W(1.0f), PL(3, 1.5f, 6.0f, 6.0f, 6.0f, 9.5f, 2.5f),
                                   END };
static const float I_SC_FILTER[] = { W(1.3f), PL(7, 1.0f, 6.0f, 3.3f, 3.5f, 5.6f, 6.5f, 8.0f, 3.5f, 10.4f, 6.5f, 12.7f, 3.5f, 15.0f, 6.0f),
                                     L(1.5f, 11.5f, 14.5f, 11.5f), D(6.0f, 11.5f, 1.8f), A(0.5f), L(1.5f, 14.5f, 14.5f, 14.5f), END };
static const float I_SC_DYNTOPO[] = { W(1.2f), PG(3, 8.0f, 1.5f, 14.5f, 13.5f, 1.5f, 13.5f), L(4.8f, 7.5f, 11.2f, 7.5f),
                                      L(4.8f, 7.5f, 8.0f, 13.5f), L(11.2f, 7.5f, 8.0f, 13.5f), END };
static const float I_SC_REMESH[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.6f), L(5.8f, 1.5f, 5.8f, 14.5f), L(10.2f, 1.5f, 10.2f, 14.5f),
                                     L(1.5f, 5.8f, 14.5f, 5.8f), L(1.5f, 10.2f, 14.5f, 10.2f), END };
static const float I_SC_MULTIRES[] = { W(1.2f), R(1.5f, 6.5f, 8.5f, 14.5f, 0.4f), R(4.5f, 4.0f, 11.5f, 12.0f, 0.4f), A(0.6f),
                                       R(7.5f, 1.5f, 14.5f, 9.5f, 0.4f), END };
// Hair: strands growing from a surface line, bending one way; Scatter: small shapes spread over a surface line.
static const float I_HAIR[] = { W(1.6f), L(1.5f, 14.5f, 14.5f, 14.5f), W(1.2f), PL(3, 3.5f, 14.0f, 3.0f, 8.0f, 5.5f, 2.5f),
                                PL(3, 7.0f, 14.0f, 6.5f, 7.0f, 9.5f, 1.5f), PL(3, 10.5f, 14.0f, 10.5f, 8.0f, 13.5f, 3.5f), END };
static const float I_SCATTER[] = { W(1.6f), L(1.0f, 14.5f, 15.0f, 14.5f), D(3.5f, 11.5f, 2.0f), RF(7.0f, 6.0f, 10.0f, 13.0f, 0.5f),
                                   PF(3, 11.5f, 13.0f, 14.5f, 13.0f, 13.0f, 8.5f), A(0.5f), D(5.5f, 4.0f, 1.2f), D(12.5f, 3.0f, 1.0f), END };
// The grooming brushes: a strand (or a few) and what the brush does to it
static const float I_HB_COMB[] = { W(1.3f), RF(1.5f, 1.5f, 14.5f, 4.5f, 0.6f), L(3.5f, 4.5f, 3.5f, 13.5f), L(6.5f, 4.5f, 6.5f, 13.5f),
                                   L(9.5f, 4.5f, 9.5f, 13.5f), L(12.5f, 4.5f, 12.5f, 13.5f), END };
static const float I_HB_DELETE[] = { W(1.3f), PL(3, 4.0f, 14.5f, 3.5f, 8.0f, 6.0f, 2.0f), W(1.6f), L(8.5f, 8.0f, 14.5f, 14.0f),
                                     L(14.5f, 8.0f, 8.5f, 14.0f), END };
static const float I_HB_ADD[] = { W(1.3f), PL(3, 4.0f, 14.5f, 3.5f, 8.0f, 6.0f, 2.0f), W(1.6f), L(11.5f, 7.5f, 11.5f, 14.5f),
                                  L(8.0f, 11.0f, 15.0f, 11.0f), END };
static const float I_HB_DENSITY[] = { D(3, 3, 1.2f), D(8, 3, 1.2f), D(13, 3, 1.2f), D(5.5f, 8, 1.2f), D(10.5f, 8, 1.2f), D(3, 13, 1.2f),
                                      D(8, 13, 1.2f), D(13, 13, 1.2f), END };
static const float I_HB_SNAKE[] = { W(1.4f), PL(5, 2.0f, 14.5f, 3.0f, 9.0f, 7.0f, 7.0f, 11.0f, 5.0f, 12.5f, 2.0f), D(12.5f, 2.0f, 1.6f), END };
static const float I_HB_GROW[] = { W(1.3f), L(4.0f, 14.5f, 4.0f, 6.0f), A(0.5f), L(4.0f, 6.0f, 4.0f, 2.0f), A(1), W(1.5f),
                                   L(11.5f, 14.0f, 11.5f, 3.0f), PF(3, 9.0f, 5.5f, 14.0f, 5.5f, 11.5f, 1.5f), END };
static const float I_HB_PINCH[] = { W(1.3f), PL(3, 2.0f, 14.5f, 3.0f, 8.0f, 7.0f, 2.0f), PL(3, 14.0f, 14.5f, 13.0f, 8.0f, 9.0f, 2.0f),
                                    L(8.0f, 14.5f, 8.0f, 2.0f), END };
static const float I_HB_PUFF[] = { W(1.3f), L(8.0f, 14.5f, 8.0f, 2.0f), L(8.0f, 14.5f, 3.0f, 4.0f), L(8.0f, 14.5f, 13.0f, 4.0f),
                                   L(8.0f, 14.5f, 1.5f, 9.0f), L(8.0f, 14.5f, 14.5f, 9.0f), END };
static const float I_HB_SMOOTH[] = { W(1.4f), PL(6, 1.5f, 10.0f, 4.0f, 6.0f, 6.5f, 10.0f, 9.0f, 6.0f, 11.5f, 10.0f, 14.5f, 6.0f), END };
static const float I_HB_SLIDE[] = { W(1.3f), L(1.5f, 14.5f, 14.5f, 14.5f), PL(3, 5.0f, 14.5f, 4.5f, 9.0f, 7.0f, 4.0f), W(1.5f),
                                    L(8.5f, 11.5f, 14.0f, 11.5f), PF(3, 12.0f, 9.5f, 15.0f, 11.5f, 12.0f, 13.5f), END };

// Curve primitives: the curve, its control points and (Bezier) handles.
static const float I_CURVE_BEZIER[] = { W(1.4f), PL(7, 1.5f, 12.5f, 3.3f, 9.33f, 5.54f, 8.17f, 8.0f, 8.0f, 10.46f, 7.83f, 12.7f, 6.67f,
                                                    14.5f, 3.5f),
                                        A(0.6f), W(1.0f), L(1.5f, 12.5f, 4.5f, 3.5f), L(14.5f, 3.5f, 11.5f, 12.5f), A(1),
                                        D(4.5f, 3.5f, 1.3f), D(11.5f, 12.5f, 1.3f), RF(0.4f, 11.4f, 2.6f, 13.6f, 0.2f),
                                        RF(13.4f, 2.4f, 15.6f, 4.6f, 0.2f), END };
static const float I_CURVE_BCIRCLE[] = { W(1.4f), C(8, 8.5f, 5.2f), A(0.6f), W(1.0f), L(3.2f, 3.3f, 12.8f, 3.3f),
                                         L(3.2f, 13.7f, 12.8f, 13.7f), A(1), D(8, 3.3f, 1.3f), D(8, 13.7f, 1.3f), D(3.0f, 3.3f, 1.0f),
                                         D(13.0f, 3.3f, 1.0f), D(3.0f, 13.7f, 1.0f), D(13.0f, 13.7f, 1.0f), END };
static const float I_CURVE_NURBS[] = { W(1.4f), PL(7, 1.5f, 13.0f, 3.8f, 9.6f, 6.0f, 8.5f, 8.0f, 8.0f, 10.0f, 7.5f, 12.2f, 6.4f, 14.5f, 3.0f),
                                       A(0.55f), W(1.0f), PL(4, 1.5f, 13.0f, 4.5f, 2.5f, 11.5f, 13.5f, 14.5f, 3.0f), A(1),
                                       D(1.5f, 13.0f, 1.2f), D(4.5f, 2.5f, 1.2f), D(11.5f, 13.5f, 1.2f), D(14.5f, 3.0f, 1.2f), END };
static const float I_CURVE_NCIRCLE[] = { W(1.4f), C(8, 8, 4.6f), A(0.55f), W(1.0f), R(2.0f, 2.0f, 14.0f, 14.0f, 0), A(1),
                                         D(2.0f, 2.0f, 1.1f), D(8.0f, 2.0f, 1.1f), D(14.0f, 2.0f, 1.1f), D(14.0f, 8.0f, 1.1f),
                                         D(14.0f, 14.0f, 1.1f), D(8.0f, 14.0f, 1.1f), D(2.0f, 14.0f, 1.1f), D(2.0f, 8.0f, 1.1f), END };
static const float I_CURVE_PATH[] = { W(1.4f), L(1.5f, 8.0f, 12.0f, 8.0f), PF(3, 11.5f, 5.0f, 15.0f, 8.0f, 11.5f, 11.0f), D(2.0f, 8.0f, 1.4f),
                                      D(5.3f, 8.0f, 1.2f), D(8.6f, 8.0f, 1.2f), END };
// Lights by type (Blender's LIGHT_POINT, LIGHT_SUN, LIGHT_SPOT, LIGHT_AREA)
static const float I_LIGHT_POINT[] = { D(8, 8, 2.7f), W(1.2f), A(0.5f), C(8, 8, 5.6f), A(1), L(8, 1.2f, 8, 2.8f), L(8, 13.2f, 8, 14.8f),
                                       L(1.2f, 8, 2.8f, 8), L(13.2f, 8, 14.8f, 8), END };
static const float I_LIGHT_SUN[] = { W(1.4f), C(8, 8, 2.9f), W(1.3f), L(8, 1.0f, 8, 3.4f), L(8, 12.6f, 8, 15.0f), L(1.0f, 8, 3.4f, 8),
                                     L(12.6f, 8, 15.0f, 8), L(3.0f, 3.0f, 4.7f, 4.7f), L(11.3f, 11.3f, 13.0f, 13.0f),
                                     L(13.0f, 3.0f, 11.3f, 4.7f), L(3.0f, 13.0f, 4.7f, 11.3f), END };
static const float I_LIGHT_SPOT[] = { W(1.2f), L(8.0f, 2.5f, 2.5f, 12.0f), L(8.0f, 2.5f, 13.5f, 12.0f), E(8, 12.0f, 5.5f, 2.2f),
                                      D(8.0f, 2.5f, 1.8f), A(0.3f), PF(3, 8.0f, 2.5f, 2.5f, 12.0f, 13.5f, 12.0f), END };
static const float I_LIGHT_AREA[] = { RF(2.0f, 2.0f, 14.0f, 7.0f, 0.8f), W(1.3f), A(0.7f), L(4.0f, 9.0f, 3.0f, 14.0f),
                                      L(8.0f, 9.0f, 8.0f, 14.5f), L(12.0f, 9.0f, 13.0f, 14.0f), END };
// Hair presets: Fur (short dense strands), Long Hair (falling from a head)
static const float I_HAIR_FUR[] = { W(1.6f), L(1.0f, 14.5f, 15.0f, 14.5f), W(1.1f), L(2.0f, 14.0f, 1.5f, 9.0f), L(4.4f, 14.0f, 4.6f, 8.0f),
                                    L(6.8f, 14.0f, 6.3f, 9.0f), L(9.2f, 14.0f, 9.6f, 8.0f), L(11.6f, 14.0f, 11.2f, 9.0f),
                                    L(14.0f, 14.0f, 14.5f, 8.5f), A(0.5f), L(3.2f, 14.0f, 3.0f, 10.5f), L(8.0f, 14.0f, 8.1f, 10.5f),
                                    L(12.8f, 14.0f, 12.9f, 10.5f), END };
static const float I_HAIR_LONG[] = { W(1.3f), C(8.0f, 4.6f, 3.2f), W(1.2f), PL(4, 4.9f, 5.2f, 4.0f, 9.0f, 3.0f, 12.5f, 2.0f, 14.8f),
                                     PL(4, 11.1f, 5.2f, 12.0f, 9.0f, 13.0f, 12.5f, 14.0f, 14.8f), PL(3, 6.4f, 7.6f, 6.0f, 11.0f, 5.4f, 14.8f),
                                     PL(3, 9.6f, 7.6f, 10.0f, 11.0f, 10.6f, 14.8f), END };
// Force fields by type (Blender's FORCE_*): Force and Wind keep FORCE_FIELD and WIND
static const float I_FORCE_VORTEX[] = { W(1.4f), AR(8.0f, 8.0f, 6.2f, 180, 360), AR(9.6f, 8.0f, 4.6f, 0, 180), AR(8.0f, 8.0f, 3.0f, 180, 360),
                                        AR(9.5f, 8.0f, 1.5f, 0, 180), END };
static const float I_FORCE_MAGNETIC[] = { W(2.2f), AR(8.0f, 8.5f, 4.5f, 0, 180), L(3.5f, 8.5f, 3.5f, 4.5f), L(12.5f, 8.5f, 12.5f, 4.5f),
                                          RF(1.9f, 1.5f, 5.1f, 4.3f, 0.3f), RF(10.9f, 1.5f, 14.1f, 4.3f, 0.3f), END };
static const float I_FORCE_HARMONIC[] = { W(1.3f), PL(8, 8.0f, 1.2f, 12.8f, 2.8f, 3.2f, 5.0f, 12.8f, 7.2f, 3.2f, 9.4f, 12.8f, 11.6f, 3.2f, 13.6f,
                                                     8.0f, 14.8f),
                                          END };
static const float I_FORCE_CHARGE[] = { W(1.4f), C(8, 8, 6.2f), W(1.8f), L(4.8f, 8.0f, 11.2f, 8.0f), L(8.0f, 4.8f, 8.0f, 11.2f), END };
static const float I_FORCE_LENNARDJ[] = { D(3.8f, 8.0f, 2.6f), D(12.2f, 8.0f, 2.6f), W(1.1f), A(0.6f), C(3.8f, 8.0f, 3.6f), C(12.2f, 8.0f, 3.6f),
                                          END };
static const float I_FORCE_TURBULENCE[] = { W(1.3f), PL(9, 1.5f, 3.5f, 3.1f, 2.3f, 4.8f, 3.5f, 6.4f, 4.7f, 8.0f, 3.5f, 9.6f, 2.3f, 11.2f, 3.5f,
                                                       12.9f, 4.7f, 14.5f, 3.5f),
                                            PL(9, 1.5f, 8.0f, 3.1f, 6.8f, 4.8f, 8.0f, 6.4f, 9.2f, 8.0f, 8.0f, 9.6f, 6.8f, 11.2f, 8.0f,
                                               12.9f, 9.2f, 14.5f, 8.0f),
                                            PL(9, 1.5f, 12.5f, 3.1f, 11.3f, 4.8f, 12.5f, 6.4f, 13.7f, 8.0f, 12.5f, 9.6f, 11.3f, 11.2f, 12.5f,
                                               12.9f, 13.7f, 14.5f, 12.5f),
                                            END };
static const float I_FORCE_DRAG[] = { W(1.6f), L(4.5f, 8.0f, 14.5f, 8.0f), PF(3, 1.0f, 8.0f, 5.5f, 4.8f, 5.5f, 11.2f), A(0.55f), W(1.2f),
                                      L(8.5f, 4.0f, 14.5f, 4.0f), L(8.5f, 12.0f, 14.5f, 12.0f), END };
// Constraints by type (Blender's CON_*): copies show the source square and what it hands over, limits a bracket
// around what they hold, tracks an arrow at a target.
static const float I_CON_IK[] = { W(1.5f), PL(3, 2.5f, 13.5f, 6.0f, 6.5f, 11.0f, 5.5f), D(2.5f, 13.5f, 1.6f), D(6.0f, 6.5f, 1.6f),
                                  W(1.3f), C(12.5f, 5.0f, 2.5f), D(12.5f, 5.0f, 0.9f), END };
static const float I_CON_SPLINEIK[] = { W(1.4f), PL(7, 1.5f, 13.0f, 3.5f, 10.0f, 6.0f, 8.5f, 8.5f, 8.5f, 11.0f, 7.5f, 13.0f, 5.5f, 14.5f, 2.5f),
                                        D(1.8f, 13.0f, 1.5f), D(8.5f, 8.5f, 1.5f), D(14.2f, 2.8f, 1.5f), END };
static const float I_CON_LOCLIKE[] = { W(1.2f), R(1.5f, 1.5f, 7.0f, 7.0f, 0.8f), W(1.3f), L(11.5f, 8.8f, 11.5f, 14.2f),
                                       L(8.8f, 11.5f, 14.2f, 11.5f), PF(3, 11.5f, 7.6f, 13.0f, 9.4f, 10.0f, 9.4f),
                                       PF(3, 11.5f, 15.4f, 10.0f, 13.6f, 13.0f, 13.6f), PF(3, 7.6f, 11.5f, 9.4f, 10.0f, 9.4f, 13.0f),
                                       PF(3, 15.4f, 11.5f, 13.6f, 10.0f, 13.6f, 13.0f), END };
static const float I_CON_ROTLIKE[] = { W(1.2f), R(1.5f, 1.5f, 7.0f, 7.0f, 0.8f), W(1.4f), AR(11.3f, 11.3f, 3.3f, 300, 570),
                                       PF(3, 10.6f, 6.7f, 10.0f, 9.6f, 8.0f, 7.4f), END };
static const float I_CON_SIZELIKE[] = { W(1.2f), R(1.5f, 1.5f, 7.0f, 7.0f, 0.8f), W(1.3f), R(8.5f, 10.5f, 12.5f, 14.5f, 0.4f),
                                        L(11.5f, 11.5f, 14.5f, 8.5f), PL(3, 11.5f, 8.5f, 14.5f, 8.5f, 14.5f, 11.5f), END };
static const float I_CON_TRANSLIKE[] = { W(1.2f), R(1.5f, 1.5f, 7.0f, 7.0f, 0.8f), RF(8.5f, 8.5f, 14.5f, 14.5f, 0.8f), A(0.6f),
                                         L(6.0f, 8.0f, 8.0f, 10.0f), END };
static const float I_CON_TRACKTO[] = { W(1.3f), C(11.0f, 5.0f, 3.4f), D(11.0f, 5.0f, 1.2f), W(1.5f), L(1.8f, 14.2f, 7.0f, 9.0f),
                                       PF(3, 8.8f, 7.2f, 8.2f, 11.0f, 5.0f, 7.8f), END };
static const float I_CON_LOCKTRACK[] = { W(1.3f), C(11.5f, 5.0f, 3.0f), D(11.5f, 5.0f, 1.1f), W(1.5f), L(3.0f, 10.5f, 7.5f, 7.0f),
                                         PF(3, 9.5f, 5.6f, 8.6f, 9.0f, 6.0f, 6.2f), A(0.6f), W(1.2f), L(1.5f, 2.0f, 1.5f, 14.5f),
                                         L(1.5f, 14.5f, 6.0f, 14.5f), END };
static const float I_CON_STRETCHTO[] = { W(1.4f), L(4.0f, 8.0f, 12.0f, 8.0f), PF(3, 1.0f, 8.0f, 4.5f, 5.0f, 4.5f, 11.0f),
                                         PF(3, 15.0f, 8.0f, 11.5f, 5.0f, 11.5f, 11.0f), A(0.6f), W(1.1f), L(1.5f, 2.5f, 1.5f, 13.5f),
                                         L(14.5f, 2.5f, 14.5f, 13.5f), END };
static const float I_CON_LOCLIMIT[] = { W(1.3f), PL(4, 4.0f, 2.0f, 1.8f, 2.0f, 1.8f, 14.0f, 4.0f, 14.0f), PL(4, 12.0f, 2.0f, 14.2f, 2.0f, 14.2f, 14.0f,
                                                                                                       12.0f, 14.0f),
                                        L(5.0f, 8.0f, 11.0f, 8.0f), PF(3, 4.0f, 8.0f, 6.2f, 6.0f, 6.2f, 10.0f),
                                        PF(3, 12.0f, 8.0f, 9.8f, 6.0f, 9.8f, 10.0f), END };
static const float I_CON_ROTLIMIT[] = { W(1.3f), PL(4, 4.0f, 2.0f, 1.8f, 2.0f, 1.8f, 14.0f, 4.0f, 14.0f), PL(4, 12.0f, 2.0f, 14.2f, 2.0f, 14.2f, 14.0f,
                                                                                                       12.0f, 14.0f),
                                        AR(8.0f, 8.0f, 3.2f, 200, 430), PF(3, 8.0f, 3.2f, 8.0f, 6.6f, 10.3f, 4.6f), END };
static const float I_CON_SIZELIMIT[] = { W(1.3f), PL(4, 4.0f, 2.0f, 1.8f, 2.0f, 1.8f, 14.0f, 4.0f, 14.0f),
                                         PL(4, 12.0f, 2.0f, 14.2f, 2.0f, 14.2f, 14.0f, 12.0f, 14.0f), R(5.0f, 5.0f, 11.0f, 11.0f, 0.4f),
                                         A(0.4f), RF(5.0f, 5.0f, 11.0f, 11.0f, 0.4f), END };
static const float I_CON_DISTLIMIT[] = { W(1.3f), C(8, 8, 6.2f), D(8, 8, 1.6f), A(0.7f), L(8.0f, 8.0f, 13.0f, 4.4f), END };
static const float I_CON_SAMEVOL[] = { W(1.3f), R(2.5f, 5.5f, 13.5f, 10.5f, 1.0f), A(0.35f), RF(2.5f, 5.5f, 13.5f, 10.5f, 1.0f), A(1),
                                       PF(3, 8.0f, 0.8f, 10.3f, 3.6f, 5.7f, 3.6f), PF(3, 8.0f, 15.2f, 5.7f, 12.4f, 10.3f, 12.4f), END };
static const float I_CON_CHILDOF[] = { RF(1.5f, 1.5f, 7.5f, 7.5f, 0.8f), W(1.2f), R(9.0f, 9.0f, 14.5f, 14.5f, 0.8f), W(1.3f),
                                       PL(3, 7.5f, 4.5f, 11.75f, 4.5f, 11.75f, 9.0f), END };
static const float I_CON_TRANSFORM[] = { W(1.2f), R(1.5f, 1.5f, 7.0f, 7.0f, 0.8f), R(9.0f, 9.0f, 14.5f, 14.5f, 0.8f), W(1.3f),
                                         L(4.25f, 9.0f, 4.25f, 12.5f), L(4.25f, 12.5f, 6.5f, 12.5f), PF(3, 8.2f, 12.5f, 6.2f, 10.8f, 6.2f, 14.2f),
                                         L(11.75f, 7.0f, 11.75f, 3.5f), L(11.75f, 3.5f, 9.5f, 3.5f), PF(3, 7.8f, 3.5f, 9.8f, 1.8f, 9.8f, 5.2f),
                                         END };
static const float I_CON_ACTION[] = { W(1.2f), A(0.55f), L(1.0f, 11.5f, 15.0f, 11.5f), A(1),
                                      PF(4, 3.5f, 8.5f, 6.0f, 11.5f, 3.5f, 14.5f, 1.0f, 11.5f), PF(4, 12.5f, 8.5f, 15.0f, 11.5f, 12.5f, 14.5f, 10.0f, 11.5f),
                                      PF(3, 6.0f, 1.5f, 11.0f, 4.5f, 6.0f, 7.5f), END };
// Collections (Blender's outliner icons): an instance: two boxes; the exclude checkbox; the
// selectable arrow; the render camera; particles colliding: two spheres touching
static const float I_COLL_INSTANCE[] = { W(1.2f), A(0.55f), R(1.5f, 1.5f, 10.0f, 9.0f, 1.0f), A(1), R(5.0f, 6.0f, 14.5f, 14.5f, 1.0f),
                                         L(5.0f, 8.5f, 14.5f, 8.5f), END };
static const float I_CHECKBOX_ON[] = { RF(2.0f, 2.0f, 14.0f, 14.0f, 2.0f), ER, W(1.8f), PL(3, 4.5f, 8.0f, 7.0f, 10.8f, 11.8f, 5.0f), END };
static const float I_CHECKBOX_OFF[] = { W(1.2f), R(2.5f, 2.5f, 13.5f, 13.5f, 2.0f), END };
static const float I_SELECT_ON[] = { PF(7, 4.0f, 1.5f, 4.0f, 13.0f, 6.8f, 10.5f, 9.0f, 14.5f, 11.0f, 13.5f, 8.8f, 9.5f, 12.5f, 9.5f), END };
static const float I_SELECT_OFF[] = { W(1.1f), A(0.6f), PG(7, 4.0f, 1.5f, 4.0f, 13.0f, 6.8f, 10.5f, 9.0f, 14.5f, 11.0f, 13.5f, 8.8f, 9.5f, 12.5f, 9.5f),
                                      END };
static const float I_RENDER_ON[] = { RF(1.5f, 5.0f, 11.0f, 12.5f, 1.0f), PF(4, 11.0f, 7.5f, 14.5f, 5.0f, 14.5f, 12.5f, 11.0f, 10.0f),
                                     ER, C(6.2f, 8.7f, 1.8f), END };
static const float I_RENDER_OFF[] = { W(1.1f), A(0.6f), R(1.5f, 5.0f, 11.0f, 12.5f, 1.0f), PG(4, 11.0f, 7.5f, 14.5f, 5.0f, 14.5f, 12.5f, 11.0f, 10.0f),
                                      END };
static const float I_COLLIDE[] = { W(1.2f), C(5.0f, 9.5f, 3.6f), C(11.3f, 6.0f, 3.6f), W(1.0f), L(8.2f, 1.5f, 8.2f, 3.0f),
                                   L(13.5f, 12.5f, 14.5f, 13.5f), L(2.0f, 2.5f, 3.0f, 3.5f), END };
// Texturing (Texture Paint mode and the Texturing workspace): a brush over a sphere, the tools, layer kinds, the shelf
static const float I_TP_TEXTURING[] = { W(1.3f), C(7.0f, 9.0f, 5.5f), A(0.5f), AR(7.0f, 9.0f, 3.2f, 180, 270), A(1), W(1.8f),
                                        L(10.5f, 5.5f, 14.5f, 1.5f), D(10.0f, 6.0f, 1.6f), END };
static const float I_TP_PAINT[] = { W(1.8f), L(9.5f, 6.5f, 14.0f, 2.0f), PF(4, 8.0f, 5.5f, 10.5f, 8.0f, 6.0f, 13.5f, 2.5f, 10.0f),
                                    A(0.5f), PF(4, 2.5f, 10.0f, 6.0f, 13.5f, 2.0f, 15.0f, 1.0f, 14.0f), END };
static const float I_TP_ERASER[] = { PF(4, 9.0f, 2.0f, 14.5f, 7.5f, 9.0f, 13.0f, 3.5f, 7.5f), A(0.45f),
                                     PF(4, 3.5f, 7.5f, 9.0f, 13.0f, 7.0f, 15.0f, 1.5f, 9.5f), A(1), W(1.2f), L(5.0f, 15.0f, 15.0f, 15.0f), END };
static const float I_TP_PROJECTION[] = { W(1.3f), R(1.5f, 1.5f, 9.5f, 9.5f, 0.8f), A(0.5f), PF(3, 2.5f, 8.5f, 5.5f, 4.5f, 8.5f, 8.5f),
                                         A(1), W(1.1f), L(9.5f, 9.5f, 14.5f, 14.5f), L(9.5f, 1.5f, 14.5f, 7.0f),
                                         L(1.5f, 9.5f, 7.0f, 14.5f), C(13.0f, 13.0f, 1.8f), END };
static const float I_TP_POLYFILL[] = { W(1.2f), PG(4, 1.5f, 3.0f, 9.0f, 1.5f, 14.5f, 7.0f, 6.0f, 14.5f), A(0.5f),
                                       PF(3, 1.5f, 3.0f, 9.0f, 1.5f, 6.0f, 14.5f), A(1), L(9.0f, 1.5f, 6.0f, 14.5f), END };
static const float I_TP_SMUDGE[] = { W(1.6f), L(2.0f, 14.0f, 6.5f, 9.5f), D(8.5f, 7.5f, 3.2f), A(0.5f), W(1.3f),
                                     PL(3, 11.0f, 5.0f, 13.0f, 3.5f, 15.0f, 1.0f), PL(3, 9.5f, 3.5f, 11.0f, 2.0f, 12.0f, 0.5f), END };
static const float I_TP_CLONE[] = { W(1.3f), C(4.5f, 11.5f, 3.0f), A(0.5f), D(4.5f, 11.5f, 3.0f), A(1), C(11.5f, 4.5f, 3.0f),
                                    W(1.0f), L(6.8f, 9.2f, 9.2f, 6.8f), D(4.5f, 11.5f, 0.8f), D(11.5f, 4.5f, 0.8f), END };
static const float I_TP_PICKER[] = { W(1.8f), L(2.5f, 13.5f, 9.0f, 7.0f), D(11.5f, 4.5f, 2.6f), W(1.3f), L(8.0f, 5.5f, 10.5f, 8.0f),
                                     D(2.5f, 13.5f, 1.1f), END };
static const float I_TP_LAYER_PAINT[] = { W(1.2f), PG(4, 1.0f, 10.5f, 8.0f, 7.0f, 15.0f, 10.5f, 8.0f, 14.0f), W(1.6f),
                                          L(8.5f, 6.5f, 13.0f, 1.5f), D(7.5f, 7.5f, 1.5f), END };
static const float I_TP_LAYER_FILL[] = { W(1.2f), PG(4, 1.0f, 10.5f, 8.0f, 7.0f, 15.0f, 10.5f, 8.0f, 14.0f),
                                         PF(5, 6.0f, 2.0f, 11.0f, 2.0f, 11.0f, 4.5f, 8.5f, 7.0f, 6.0f, 4.5f), END };
static const float I_TP_FOLDER[] = { W(1.3f), PG(6, 1.5f, 3.5f, 6.0f, 3.5f, 7.5f, 5.0f, 14.5f, 5.0f, 14.5f, 13.0f, 1.5f, 13.0f), END };
static const float I_TP_INSTANCE[] = { W(1.2f), PG(4, 1.0f, 11.0f, 8.0f, 8.0f, 15.0f, 11.0f, 8.0f, 14.0f), A(0.5f),
                                       PG(4, 1.0f, 6.0f, 8.0f, 3.0f, 15.0f, 6.0f, 8.0f, 9.0f), A(1), W(1.0f), L(8.0f, 9.0f, 8.0f, 11.0f), END };
static const float I_TP_MASK[] = { RF(1.5f, 1.5f, 14.5f, 14.5f, 2.0f), ER, RF(8.0f, 3.0f, 13.0f, 13.0f, 0.5f), PA, W(1.2f),
                                   R(1.5f, 1.5f, 14.5f, 14.5f, 2.0f), END };
static const float I_TP_EFFECT[] = { PF(8, 8.0f, 1.0f, 9.6f, 6.4f, 15.0f, 8.0f, 9.6f, 9.6f, 8.0f, 15.0f, 6.4f, 9.6f, 1.0f, 8.0f, 6.4f, 6.4f), END };
static const float I_TP_GENERATOR[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 1.5f), A(0.55f), PF(4, 1.5f, 10.0f, 6.0f, 5.5f, 10.0f, 9.0f, 14.5f, 4.0f),
                                        PF(4, 1.5f, 10.0f, 10.0f, 9.0f, 14.5f, 14.5f, 1.5f, 14.5f), END };
static const float I_TP_FILTER[] = { W(1.3f), PG(5, 1.5f, 2.0f, 14.5f, 2.0f, 9.5f, 8.5f, 9.5f, 14.0f, 6.5f, 12.5f), L(6.5f, 8.5f, 6.5f, 12.5f), END };
static const float I_TP_LEVELS[] = { RF(1.5f, 12.0f, 3.5f, 14.5f, 0.3f), RF(4.5f, 9.0f, 6.5f, 14.5f, 0.3f), RF(7.5f, 4.0f, 9.5f, 14.5f, 0.3f),
                                     RF(10.5f, 7.0f, 12.5f, 14.5f, 0.3f), A(0.5f), RF(13.0f, 11.0f, 15.0f, 14.5f, 0.3f), END };
static const float I_TP_COLOR_SELECT[] = { D(5.0f, 5.0f, 3.2f), A(0.6f), D(11.0f, 5.0f, 3.2f), A(0.35f), D(8.0f, 11.0f, 3.2f), A(1), W(1.2f),
                                           C(8.0f, 11.0f, 3.2f), END };
static const float I_TP_ANCHOR[] = { W(1.4f), C(8.0f, 3.5f, 2.0f), L(8.0f, 5.5f, 8.0f, 14.5f), L(4.5f, 8.0f, 11.5f, 8.0f),
                                     AR(8.0f, 9.0f, 5.5f, 20, 160), END };
static const float I_TP_SMART_MATERIAL[] = { D(7.0f, 9.0f, 5.8f), ER, AR(7.0f, 9.0f, 3.6f, 190, 260), PA,
                                             PF(8, 12.5f, 0.5f, 13.3f, 2.7f, 15.5f, 3.5f, 13.3f, 4.3f, 12.5f, 6.5f, 11.7f, 4.3f, 9.5f, 3.5f, 11.7f, 2.7f), END };
static const float I_TP_SMART_MASK[] = { W(1.2f), C(7.0f, 9.0f, 5.8f), PF(3, 7.0f, 3.2f, 7.0f, 14.8f, 1.2f, 9.0f), D(7.0f, 9.0f, 0.1f),
                                         PF(8, 12.5f, 0.5f, 13.3f, 2.7f, 15.5f, 3.5f, 13.3f, 4.3f, 12.5f, 6.5f, 11.7f, 4.3f, 9.5f, 3.5f, 11.7f, 2.7f), END };
static const float I_TP_ALPHA[] = { A(0.35f), D(8.0f, 8.0f, 6.5f), A(0.7f), D(8.0f, 8.0f, 4.5f), A(1), D(8.0f, 8.0f, 2.5f), END };
static const float I_TP_SHELF[] = { W(1.3f), L(1.0f, 14.5f, 15.0f, 14.5f), RF(2.0f, 7.0f, 5.5f, 13.5f, 0.6f), RF(6.5f, 4.0f, 9.5f, 13.5f, 0.6f),
                                    A(0.55f), RF(10.5f, 9.0f, 14.0f, 13.5f, 0.6f), END };
static const float I_TP_TEX2D[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.8f), A(0.5f), RF(1.5f, 1.5f, 8.0f, 8.0f, 0.8f), RF(8.0f, 8.0f, 14.5f, 14.5f, 0.8f),
                                    A(1), PG(3, 3.5f, 12.5f, 7.5f, 4.0f, 12.0f, 11.0f), END };
static const float I_TP_BAKE[] = { W(1.3f), R(1.5f, 6.5f, 14.5f, 14.5f, 1.2f), L(1.5f, 9.5f, 14.5f, 9.5f), A(0.6f),
                                   PL(3, 5.0f, 1.0f, 4.0f, 3.0f, 5.0f, 5.0f), PL(3, 9.0f, 1.0f, 8.0f, 3.0f, 9.0f, 5.0f), PL(3, 13.0f, 1.0f, 12.0f, 3.0f, 13.0f, 5.0f), END };
static const float I_TP_EXPORT[] = { W(1.3f), R(1.5f, 4.5f, 10.5f, 14.5f, 1.0f), A(0.5f), RF(3.0f, 9.0f, 9.0f, 13.0f, 0.4f), A(1), W(1.6f),
                                     L(8.5f, 7.5f, 14.5f, 1.5f), PF(3, 10.0f, 1.5f, 14.5f, 1.5f, 14.5f, 6.0f), END };
static const float I_TP_SYMMETRY[] = { W(1.2f), C(4.5f, 8.0f, 3.0f), A(0.5f), D(11.5f, 8.0f, 3.0f), A(1), W(1.0f), L(8.0f, 1.0f, 8.0f, 3.0f),
                                       L(8.0f, 5.0f, 8.0f, 7.0f), L(8.0f, 9.0f, 8.0f, 11.0f), L(8.0f, 13.0f, 8.0f, 15.0f), END };
static const float I_TP_TEXSET[] = { W(1.2f), R(1.5f, 1.5f, 10.0f, 10.0f, 0.8f), A(0.6f), R(4.0f, 4.0f, 12.5f, 12.5f, 0.8f), A(0.35f),
                                     RF(6.5f, 6.5f, 14.5f, 14.5f, 0.8f), END };
// Rigid bodies: a falling box with motion lines, a box on hatched ground, two boxes on a joint, chain links, falling
// dominoes, a world (box and ball on the ground), a ball
static const float I_RB_BODY[] = { RF(5.0f, 4.5f, 12.5f, 12.0f, 1.0f), W(1.2f), A(0.6f), L(1.5f, 2.0f, 1.5f, 6.0f),
                                   L(3.2f, 1.0f, 3.2f, 4.0f), A(1), L(1.0f, 14.5f, 15.0f, 14.5f), END };
static const float I_RB_PASSIVE[] = { W(1.3f), R(4.0f, 3.0f, 12.0f, 11.0f, 1.0f), RF(1.0f, 12.0f, 15.0f, 15.0f, 0.5f), ER,
                                      W(0.9f), L(3.0f, 15.0f, 5.0f, 12.5f), L(7.0f, 15.0f, 9.0f, 12.5f), L(11.0f, 15.0f, 13.0f, 12.5f), END };
static const float I_RB_CONSTRAINT[] = { RF(1.0f, 8.5f, 6.5f, 14.0f, 0.8f), RF(9.5f, 2.0f, 15.0f, 7.5f, 0.8f), W(1.3f),
                                         L(5.0f, 10.0f, 11.0f, 6.0f), D(8.0f, 8.0f, 1.8f), END };
static const float I_RB_CHAIN[] = { W(1.4f), E(4.5f, 11.5f, 3.6f, 2.2f), E(11.5f, 4.5f, 3.6f, 2.2f), A(0.7f), W(1.6f),
                                    L(5.8f, 8.0f, 10.2f, 8.0f), A(1), W(1.2f), L(7.0f, 6.0f, 9.0f, 10.0f), END };
static const float I_RB_DOMINO[] = { RF(1.5f, 4.0f, 4.0f, 14.0f, 0.5f), PF(4, 6.0f, 14.0f, 8.5f, 14.0f, 13.5f, 6.0f, 11.5f, 4.8f),
                                     A(0.6f), PF(4, 10.0f, 14.0f, 12.5f, 14.0f, 15.5f, 11.0f, 14.5f, 9.5f), END };
static const float I_RB_WORLD[] = { RF(2.0f, 6.0f, 8.0f, 12.0f, 0.8f), D(11.8f, 9.0f, 3.0f), W(1.2f), L(1.0f, 14.0f, 15.0f, 14.0f),
                                    A(0.6f), L(11.8f, 1.5f, 11.8f, 4.5f), END };
static const float I_RB_BALL[] = { D(8.0f, 7.0f, 5.0f), ER, D(6.2f, 5.2f, 1.4f), PA, W(1.2f), L(2.0f, 14.5f, 14.0f, 14.5f), END };

// Destruction and foliage (ui_destruction.c)
static const float I_DS_FRACTURE[] = { W(1.2f), R(2.0f, 2.0f, 14.0f, 14.0f, 1.0f), W(1.1f), PL(4, 8.5f, 2.0f, 7.2f, 6.2f, 9.3f, 9.2f, 6.5f, 14.0f),
                                       L(7.2f, 6.2f, 2.0f, 8.0f), L(9.3f, 9.2f, 14.0f, 11.0f), END };
static const float I_DS_GLASS[] = { W(1.1f), R(1.8f, 1.8f, 14.2f, 14.2f, 0.4f), W(0.9f), L(8, 8, 8, 1.8f), L(8, 8, 14.2f, 5.0f),
                                    L(8, 8, 13.0f, 14.2f), L(8, 8, 4.0f, 14.2f), L(8, 8, 1.8f, 6.0f), C(8, 8, 2.8f), END };
static const float I_DS_WOOD[] = { W(1.2f), C(8, 8, 6.2f), W(0.9f), C(8, 8, 3.8f), D(8, 8, 1.2f), W(1.2f), L(9.0f, 7.0f, 13.6f, 2.8f), END };
static const float I_DS_GLUE[] = { W(1.2f), R(1.5f, 4.0f, 7.2f, 12.0f, 0.8f), R(8.8f, 4.0f, 14.5f, 12.0f, 0.8f), D(8.0f, 6.0f, 0.9f),
                                   D(8.0f, 10.0f, 0.9f), END };
static const float I_DS_BREAK_HERE[] = { W(1.2f), C(8, 8, 5.0f), L(8, 1.0f, 8, 4.0f), L(8, 12.0f, 8, 15.0f), L(1.0f, 8, 4.0f, 8),
                                         L(12.0f, 8, 15.0f, 8), D(8, 8, 1.4f), END };
static const float I_DS_EXPLODE[] = { PF(16, 8.0f, 0.8f, 9.4f, 5.2f, 13.8f, 3.2f, 11.2f, 6.9f, 15.2f, 8.0f, 11.2f, 9.1f, 13.8f, 12.8f, 9.4f, 10.8f,
                                          8.0f, 15.2f, 6.6f, 10.8f, 2.2f, 12.8f, 4.8f, 9.1f, 0.8f, 8.0f, 4.8f, 6.9f, 2.2f, 3.2f, 6.6f, 5.2f),
                                      END };
static const float I_FL_TREE[] = { W(1.3f), C(8.0f, 5.8f, 4.6f), W(1.7f), L(8.0f, 15.0f, 8.0f, 9.0f), W(1.1f), L(8.0f, 11.5f, 10.5f, 9.0f), END };
static const float I_FL_BUSH[] = { W(1.2f), C(4.8f, 10.2f, 3.4f), C(11.2f, 10.2f, 3.4f), C(8.0f, 6.0f, 3.6f), L(1.0f, 14.5f, 15.0f, 14.5f), END };
static const float I_FL_GRASS[] = { W(1.2f), PL(3, 3.0f, 15.0f, 3.8f, 8.5f, 1.8f, 3.0f), PL(3, 7.5f, 15.0f, 7.6f, 6.5f, 9.2f, 1.2f),
                                    PL(3, 11.5f, 15.0f, 11.6f, 9.0f, 14.2f, 4.0f), END };

// Fire and smoke (smoke.h, volume_object.h)
static const float I_SIM_SMOKE[] = { D(4.6f, 10.6f, 3.0f), D(10.9f, 10.1f, 3.4f), D(7.7f, 6.1f, 3.4f), D(8.2f, 11.4f, 2.9f), ER,
                                     RF(0, 13.7f, 16, 16, 0), D(7.7f, 6.1f, 1.6f), PA, A(0.55f), D(7.7f, 6.1f, 1.6f), END };
static const float I_SIM_FIRE[] = { PF(10, 8.0f, 0.8f, 10.8f, 4.6f, 12.6f, 8.2f, 12.4f, 11.6f, 10.2f, 14.6f, 5.8f, 14.6f, 3.6f, 11.6f, 3.4f,
                                        8.4f, 5.4f, 6.2f, 6.8f, 3.4f),
                                    ER, PF(6, 8.0f, 7.2f, 9.9f, 10.0f, 9.7f, 12.6f, 8.0f, 13.6f, 6.3f, 12.6f, 6.1f, 10.0f), PA, A(0.6f),
                                    PF(6, 8.0f, 7.2f, 9.9f, 10.0f, 9.7f, 12.6f, 8.0f, 13.6f, 6.3f, 12.6f, 6.1f, 10.0f), END };
static const float I_SIM_EXPLOSION[] = { PF(16, 8.0f, 0.6f, 9.4f, 4.6f, 13.2f, 2.8f, 11.4f, 6.6f, 15.4f, 8.0f, 11.4f, 9.4f, 13.2f, 13.2f,
                                             9.4f, 11.4f, 8.0f, 15.4f, 6.6f, 11.4f, 2.8f, 13.2f, 4.6f, 9.4f, 0.6f, 8.0f, 4.6f, 6.6f,
                                             2.8f, 2.8f, 6.6f, 4.6f),
                                         ER, D(8, 8, 2.2f), PA, A(0.6f), D(8, 8, 2.2f), END };
static const float I_VOLUME[] = { W(1.2f), PG(6, 8.0f, 1.5f, 14.0f, 4.75f, 14.0f, 11.25f, 8.0f, 14.5f, 2.0f, 11.25f, 2.0f, 4.75f), A(0.55f),
                                  D(6.6f, 9.4f, 2.0f), D(9.6f, 9.0f, 2.2f), D(8.0f, 6.9f, 2.1f), END };
static const float I_SMOKE_DOMAIN[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 1.0f), D(5.6f, 10.0f, 2.1f), D(10.2f, 9.6f, 2.4f),
                                        D(7.9f, 7.0f, 2.4f), ER, RF(2.2f, 11.7f, 13.8f, 13.8f, 0), END };
static const float I_SMOKE_EMITTER[] = { D(8.0f, 11.2f, 3.3f), W(1.4f), L(8.0f, 6.6f, 8.0f, 1.6f), PL(3, 5.6f, 3.9f, 8.0f, 1.5f, 10.4f, 3.9f),
                                         A(0.6f), L(3.4f, 7.6f, 2.4f, 3.8f), L(12.6f, 7.6f, 13.6f, 3.8f), END };
static const float I_SMOKE_COLLIDER[] = { RF(10.6f, 1.5f, 13.6f, 14.5f, 0.6f), W(1.3f), AR(10.2f, 8.0f, 6.0f, 150, 210), A(0.6f),
                                          AR(10.2f, 8.0f, 3.4f, 140, 220), END };
// Compositor (compositor.c): two nodes linked, the output one showing a picture (a sun over a hill)
static const float I_COMPOSITOR[] = { RF(0.8f, 5.0f, 5.6f, 11.0f, 0.8f), W(1.3f), L(5.6f, 8.0f, 7.6f, 8.0f),
                                      R(7.6f, 2.5f, 15.2f, 13.5f, 1.0f), D(12.2f, 5.6f, 1.3f),
                                      PF(4, 8.4f, 12.8f, 11.0f, 8.6f, 12.8f, 10.6f, 14.4f, 12.8f), END };

#define TL_ICON_PROG(name) I_##name,
// Asset Browser (asset_browser.c)
static const float I_AS_BROWSER[] = { W(1.3f), R(1.5f, 2.5f, 14.5f, 13.5f, 1.2f), L(1.5f, 5.5f, 14.5f, 5.5f), RF(3.5f, 7.5f, 6.5f, 11.5f, 0.5f),
                                      RF(7.5f, 7.5f, 10.5f, 11.5f, 0.5f), RF(11.5f, 7.5f, 12.8f, 11.5f, 0.3f), END };
static const float I_AS_FOLDER[] = { PF(6, 1.5f, 3.0f, 6.0f, 3.0f, 7.5f, 4.8f, 14.5f, 4.8f, 14.5f, 13.0f, 1.5f, 13.0f), END };
static const float I_AS_FOLDER_OPEN[] = { W(1.3f), PG(6, 1.5f, 3.0f, 6.0f, 3.0f, 7.5f, 4.8f, 13.0f, 4.8f, 13.0f, 6.8f, 1.5f, 6.8f),
                                          PF(4, 1.5f, 13.0f, 3.5f, 7.0f, 15.0f, 7.0f, 12.8f, 13.0f), END };
static const float I_AS_FILTER[] = { PF(6, 1.5f, 2.5f, 14.5f, 2.5f, 9.5f, 8.5f, 9.5f, 13.0f, 6.5f, 14.5f, 6.5f, 8.5f), END };
static const float I_AS_GRID[] = { RF(1.5f, 1.5f, 7.0f, 7.0f, 1.0f), RF(9.0f, 1.5f, 14.5f, 7.0f, 1.0f), RF(1.5f, 9.0f, 7.0f, 14.5f, 1.0f),
                                   RF(9.0f, 9.0f, 14.5f, 14.5f, 1.0f), END };
static const float I_AS_LIST[] = { D(2.6f, 4.0f, 1.3f), D(2.6f, 8.0f, 1.3f), D(2.6f, 12.0f, 1.3f), W(1.6f), L(5.5f, 4.0f, 14.5f, 4.0f),
                                   L(5.5f, 8.0f, 14.5f, 8.0f), L(5.5f, 12.0f, 14.5f, 12.0f), END };
static const float I_AS_LIBRARY[] = { RF(1.5f, 3.0f, 4.5f, 14.0f, 0.4f), RF(5.5f, 2.0f, 8.5f, 14.0f, 0.4f),
                                      PF(4, 9.6f, 4.2f, 12.2f, 3.2f, 15.0f, 13.0f, 12.4f, 14.0f), END };
static const float I_AS_HDRI[] = { W(1.2f), C(8, 8, 6.3f), D(10.5f, 5.2f, 1.6f), L(1.7f, 9.5f, 14.3f, 9.5f), A(0.55f),
                                   AR(8, 8, 3.8f, 20, 160), END };
// Cloth, soft bodies and ropes (cloth.c): a hanging cloth with folds, a squashed jelly, a curved rope
static const float I_CLOTH[] = { W(1.6f), L(1.5f, 2.0f, 14.5f, 2.0f), A(0.75f),
                                 PF(9, 2.5f, 2.5f, 13.5f, 2.5f, 12.8f, 9.0f, 14.5f, 14.0f, 11.0f, 12.5f, 8.0f, 14.5f, 5.0f, 12.5f, 1.5f, 14.0f, 3.2f, 9.0f),
                                 ER, W(1.0f), PL(3, 5.5f, 3.5f, 6.2f, 8.0f, 5.0f, 12.0f), PL(3, 10.5f, 3.5f, 9.8f, 8.0f, 11.0f, 12.0f), END };
static const float I_SOFTBODY[] = { A(0.8f), PF(8, 2.0f, 14.0f, 1.5f, 10.5f, 4.0f, 7.0f, 8.0f, 6.0f, 12.0f, 7.0f, 14.5f, 10.5f, 14.0f, 14.0f, 8.0f, 14.5f),
                                    ER, D(5.5f, 9.5f, 1.4f), PA, W(1.2f), L(0.5f, 15.0f, 15.5f, 15.0f), END };
static const float I_ROPE[] = { W(2.4f), PL(5, 1.5f, 3.0f, 5.0f, 2.0f, 8.0f, 7.0f, 11.0f, 12.0f, 14.5f, 13.0f), ER, W(0.9f),
                                L(3.0f, 1.5f, 3.6f, 3.6f), L(6.4f, 2.6f, 6.0f, 5.0f), L(8.8f, 6.4f, 7.4f, 8.2f), L(10.4f, 10.0f, 11.8f, 11.4f),
                                L(12.8f, 11.4f, 13.0f, 14.0f), PA, END };

// Grass fields (grass.h): blades on the ground, and blades bent by the wind
static const float I_GRASS_FIELD[] = { W(1.1f), PL(3, 2.0f, 14.5f, 2.4f, 9.0f, 1.0f, 5.0f), PL(3, 5.0f, 14.5f, 5.2f, 7.5f, 6.2f, 2.5f),
                                       PL(3, 8.0f, 14.5f, 7.9f, 8.5f, 8.6f, 1.2f), PL(3, 11.0f, 14.5f, 11.0f, 9.0f, 12.6f, 4.0f),
                                       PL(3, 14.0f, 14.5f, 13.8f, 10.0f, 15.0f, 6.5f), W(1.4f), L(0.5f, 15.0f, 15.5f, 15.0f), END };
static const float I_GRASS_WIND[] = { W(1.1f), PL(3, 3.0f, 14.5f, 4.5f, 10.0f, 8.0f, 7.0f), PL(3, 7.0f, 14.5f, 8.5f, 10.5f, 12.0f, 8.0f),
                                      PL(3, 11.0f, 14.5f, 12.4f, 11.5f, 15.0f, 10.0f), A(0.7f), W(1.0f), L(1.0f, 2.5f, 11.0f, 2.5f),
                                      L(3.0f, 5.0f, 14.0f, 5.0f), END };

// Liquids (liquid.c): a drop, the domain box with water, an emitter (a drop out of a nozzle), a collider (a wall the
// water splashes on), a drain (water into a hole), a wave
static const float I_LIQUID[] = { PF(9, 8.0f, 1.0f, 10.5f, 5.0f, 12.6f, 8.6f, 12.4f, 11.6f, 10.4f, 14.0f, 8.0f, 14.8f, 5.6f, 14.0f,
                                     3.6f, 11.6f, 3.4f, 8.6f), END };
static const float I_LQ_DOMAIN[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.8f), A(0.7f), RF(2.5f, 8.5f, 13.5f, 13.5f, 0.4f), END };
static const float I_LQ_FLOW[] = { W(1.4f), R(1.5f, 1.5f, 7.5f, 5.0f, 0.6f), L(4.5f, 5.0f, 4.5f, 7.0f), A(0.8f),
                                   PF(7, 4.5f, 8.0f, 6.4f, 10.8f, 6.8f, 12.8f, 5.6f, 14.6f, 3.4f, 14.6f, 2.2f, 12.8f, 2.6f, 10.8f),
                                   A(0.5f), D(11.5f, 11.0f, 1.5f), D(13.0f, 6.0f, 1.0f), END };
static const float I_LQ_EFFECTOR[] = { RF(10.5f, 1.5f, 14.5f, 14.5f, 0.6f), A(0.7f), W(1.4f), AR(10.0f, 8.0f, 5.0f, 120, 240),
                                       D(3.0f, 4.0f, 1.2f), D(2.5f, 12.0f, 1.2f), END };
static const float I_LQ_DRAIN[] = { W(1.3f), E(8.0f, 12.0f, 6.0f, 2.2f), A(0.8f), RF(6.5f, 1.5f, 9.5f, 9.5f, 1.2f),
                                    PF(3, 5.0f, 8.0f, 11.0f, 8.0f, 8.0f, 11.5f), END };
static const float I_LQ_WAVE[] = { W(1.6f), PL(7, 1.0f, 9.0f, 3.5f, 6.0f, 6.5f, 5.5f, 8.5f, 8.0f, 10.5f, 10.5f, 13.0f, 10.0f, 15.0f, 7.0f),
                                   A(0.6f), W(1.2f), PL(5, 1.0f, 13.0f, 4.5f, 11.5f, 8.0f, 13.0f, 11.5f, 14.5f, 15.0f, 13.0f), END };
// Deformable terrain (granular*.c)
static const float I_TERRAIN[] = { PF(7, 0.5f, 11.0f, 4.0f, 8.5f, 7.0f, 9.5f, 10.5f, 6.5f, 15.5f, 10.0f, 15.5f, 15.0f, 0.5f, 15.0f),
                                   A(0.75f), D(6.0f, 4.5f, 1.0f), D(9.5f, 2.8f, 0.9f), D(12.5f, 4.0f, 0.8f), END };
static const float I_TERRAIN_SAND[] = { PF(6, 0.5f, 13.0f, 5.5f, 6.0f, 9.0f, 9.5f, 11.0f, 8.5f, 15.5f, 13.0f, 0.5f, 13.0f), A(0.6f),
                                        D(3.0f, 15.0f, 0.7f), D(7.0f, 15.0f, 0.7f), D(11.0f, 15.0f, 0.7f), D(14.5f, 15.0f, 0.7f),
                                        D(10.5f, 4.0f, 0.8f), D(13.0f, 6.0f, 0.7f), END };
static const float I_TERRAIN_MUD[] = { PF(8, 0.5f, 12.5f, 2.5f, 10.5f, 5.0f, 11.5f, 8.0f, 10.0f, 11.0f, 11.0f, 15.5f, 10.5f, 15.5f, 15.0f,
                                          0.5f, 15.0f),
                                       E(5.5f, 5.5f, 1.6f, 2.0f), D(10.5f, 3.5f, 1.3f), D(12.5f, 7.0f, 0.9f), END };
static const float I_TERRAIN_SNOW[] = { PF(6, 0.5f, 12.0f, 4.0f, 10.0f, 8.0f, 10.8f, 12.0f, 9.5f, 15.5f, 12.0f, 15.5f, 15.0f), W(1.2f),
                                        L(8.0f, 1.0f, 8.0f, 8.0f), L(4.9f, 2.8f, 11.1f, 6.2f), L(4.9f, 6.2f, 11.1f, 2.8f), END };
static const float I_TERRAIN_TRAIL[] = { A(0.45f), RF(0.5f, 11.0f, 15.5f, 15.0f, 0.5f), A(1), E(4.5f, 9.5f, 1.5f, 2.6f),
                                         E(10.5f, 4.5f, 1.5f, 2.6f), D(4.5f, 5.6f, 0.8f), D(10.5f, 0.9f, 0.7f), END };
static const float I_TERRAIN_CREATURE[] = { PF(7, 0.5f, 12.0f, 3.5f, 10.5f, 5.5f, 11.5f, 10.5f, 11.5f, 12.5f, 10.5f, 15.5f, 12.0f, 15.5f,
                                               15.0f),
                                            PF(9, 5.0f, 11.5f, 5.5f, 6.0f, 6.5f, 3.0f, 8.0f, 6.0f, 9.0f, 2.5f, 10.0f, 6.0f, 10.5f, 3.5f,
                                               11.0f, 11.5f, 8.0f, 12.0f),
                                            A(0.7f), D(2.5f, 7.0f, 0.8f), D(13.5f, 6.0f, 0.8f), D(13.0f, 2.5f, 0.6f), END };

// Lighting (light.h, ui_lighting.c): the workspace (a bulb), placing a highlight on a sphere, along a normal, aiming,
// orbiting, solo, a rig of lights around a subject, an IES lobe, a gobo, a portal, false color bands, the mixer's
// faders, linking, a softbox, a thermometer
static const float I_LT_LIGHTING[] = { W(1.3f), C(8.0f, 6.5f, 4.6f), L(6.2f, 11.2f, 6.2f, 13.0f), L(9.8f, 11.2f, 9.8f, 13.0f),
                                       L(6.0f, 13.2f, 10.0f, 13.2f), L(6.8f, 15.0f, 9.2f, 15.0f), A(0.6f), AR(8.0f, 6.5f, 2.6f, 190, 270),
                                       END };
static const float I_LT_HIGHLIGHT[] = { W(1.3f), C(9.0f, 10.0f, 5.0f), D(7.2f, 8.2f, 1.5f), D(2.5f, 2.5f, 1.8f), A(0.6f),
                                        L(3.6f, 3.6f, 6.4f, 7.2f), END };
static const float I_LT_DIFFUSE[] = { W(1.5f), L(1.0f, 14.0f, 15.0f, 14.0f), W(1.2f), L(8.0f, 13.5f, 8.0f, 6.0f),
                                      PF(3, 5.8f, 7.5f, 10.2f, 7.5f, 8.0f, 4.6f), D(8.0f, 2.2f, 1.8f), END };
static const float I_LT_AIM[] = { W(1.3f), C(8.0f, 8.0f, 5.0f), L(8.0f, 0.8f, 8.0f, 4.5f), L(8.0f, 11.5f, 8.0f, 15.2f),
                                  L(0.8f, 8.0f, 4.5f, 8.0f), L(11.5f, 8.0f, 15.2f, 8.0f), D(8.0f, 8.0f, 1.3f), END };
static const float I_LT_ORBIT[] = { W(1.4f), AR(8.0f, 8.0f, 5.6f, 40, 320), PF(3, 11.0f, 1.0f, 14.6f, 4.6f, 10.0f, 5.8f),
                                    D(8.0f, 8.0f, 1.8f), END };
static const float I_LT_SOLO[] = { W(1.7f), PL(7, 11.5f, 4.2f, 9.6f, 2.6f, 6.2f, 2.8f, 4.6f, 5.0f, 11.2f, 10.5f, 9.8f, 13.4f, 4.4f, 12.4f),
                                   END };
static const float I_LT_RIG[] = { D(8.0f, 9.5f, 2.4f), D(2.4f, 4.0f, 1.5f), D(13.6f, 4.0f, 1.5f), D(8.0f, 2.0f, 1.3f), W(1.0f), A(0.55f),
                                  L(3.5f, 5.0f, 6.4f, 8.2f), L(12.5f, 5.0f, 9.6f, 8.2f), L(8.0f, 3.3f, 8.0f, 7.0f), END };
static const float I_LT_IES[] = { D(8.0f, 2.2f, 1.6f), W(1.3f), PG(8, 8.0f, 3.8f, 4.0f, 7.5f, 2.6f, 11.5f, 5.0f, 14.6f, 11.0f, 14.6f,
                                                                 13.4f, 11.5f, 12.0f, 7.5f, 8.0f, 3.8f),
                                  A(0.5f), L(8.0f, 3.8f, 8.0f, 14.6f), END };
static const float I_LT_GOBO[] = { W(1.3f), R(1.5f, 1.5f, 14.5f, 14.5f, 1.0f), L(8.0f, 1.5f, 8.0f, 14.5f), L(1.5f, 8.0f, 14.5f, 8.0f),
                                   A(0.45f), RF(2.5f, 2.5f, 7.0f, 7.0f, 0), RF(9.0f, 9.0f, 13.5f, 13.5f, 0), END };
static const float I_LT_PORTAL[] = { W(1.3f), R(2.0f, 1.5f, 14.0f, 14.5f, 0.8f), L(8.0f, 1.5f, 8.0f, 14.5f), A(0.55f),
                                     RF(3.0f, 2.5f, 7.0f, 7.5f, 0), RF(9.0f, 2.5f, 13.0f, 7.5f, 0), END };
static const float I_LT_FALSECOLOR[] = { RF(1.0f, 3.0f, 4.5f, 13.0f, 0.3f), A(0.75f), RF(4.8f, 3.0f, 8.3f, 13.0f, 0), A(0.5f),
                                         RF(8.6f, 3.0f, 12.1f, 13.0f, 0), A(0.28f), RF(12.4f, 3.0f, 15.0f, 13.0f, 0.3f), END };
static const float I_LT_MIXER[] = { W(1.2f), L(3.5f, 1.5f, 3.5f, 14.5f), L(8.0f, 1.5f, 8.0f, 14.5f), L(12.5f, 1.5f, 12.5f, 14.5f),
                                    RF(1.8f, 9.0f, 5.2f, 11.5f, 0.6f), RF(6.3f, 4.0f, 9.7f, 6.5f, 0.6f), RF(10.8f, 7.0f, 14.2f, 9.5f, 0.6f),
                                    END };
static const float I_LT_LINK[] = { W(1.4f), R(1.2f, 5.0f, 9.0f, 11.0f, 3.0f), R(7.0f, 5.0f, 14.8f, 11.0f, 3.0f), END };
static const float I_LT_SOFTBOX[] = { RF(2.0f, 2.0f, 14.0f, 9.5f, 0.8f), W(1.2f), A(0.6f), L(2.5f, 9.5f, 6.5f, 14.0f),
                                      L(13.5f, 9.5f, 9.5f, 14.0f), L(6.5f, 14.0f, 9.5f, 14.0f), END };
static const float I_LT_TEMPERATURE[] = { W(1.3f), R(6.3f, 1.2f, 9.7f, 11.0f, 1.7f), D(8.0f, 12.6f, 2.6f), L(8.0f, 5.0f, 8.0f, 12.0f),
                                          A(0.6f), L(10.8f, 3.5f, 13.0f, 3.5f), L(10.8f, 6.0f, 13.0f, 6.0f), END };

// Interface (the Outliner): the monitor of Disable in Viewports, faded; a collection with a plus (New Collection)
static const float I_MONITOR_OFF[] = { W(1.1f), A(0.6f), R(1.5f, 2.0f, 14.5f, 11.0f, 1.0f), L(8, 11, 8, 13.6f), L(4.5f, 14.0f, 11.5f, 14.0f), END };
static const float I_COLL_NEW[] = { W(1.2f), R(1.0f, 2.5f, 12.0f, 10.5f, 1.0f), L(1.0f, 5.2f, 12.0f, 5.2f), W(1.8f), L(12.0f, 9.0f, 12.0f, 15.0f),
                                    L(9.0f, 12.0f, 15.0f, 12.0f), END };

// Reports: a beetle (Help > Report a Bug, the status bar)
static const float I_BUG[] = { E(8.0f, 9.6f, 3.6f, 4.4f), D(8.0f, 4.4f, 2.0f), W(1.1f), L(8.0f, 6.0f, 8.0f, 13.8f),
                               L(4.6f, 7.6f, 1.8f, 6.0f), L(4.4f, 10.0f, 1.4f, 10.0f), L(4.6f, 12.4f, 1.8f, 14.2f),
                               L(11.4f, 7.6f, 14.2f, 6.0f), L(11.6f, 10.0f, 14.6f, 10.0f), L(11.4f, 12.4f, 14.2f, 14.2f),
                               L(6.8f, 2.8f, 5.6f, 1.0f), L(9.2f, 2.8f, 10.4f, 1.0f), END };
// Audio and the sequencer (ui_sequencer.c): strips on channels with a waveform, a note, a speaker (on / muted),
// scissors (cut), a waveform, a headphone (solo)
static const float I_SEQUENCER[] = { RF(1.0f, 2.0f, 9.0f, 6.5f, 1.0f), RF(5.0f, 9.5f, 15.0f, 14.0f, 1.0f), ER, W(1.0f),
                                     L(6.5f, 10.5f, 6.5f, 13.0f), L(8.5f, 10.0f, 8.5f, 13.5f), L(10.5f, 11.0f, 10.5f, 12.5f),
                                     L(12.5f, 10.4f, 12.5f, 13.2f), PA, W(1.4f), L(11.0f, 1.0f, 11.0f, 7.5f), END };
static const float I_SOUND[] = { W(1.5f), L(6.0f, 12.5f, 6.0f, 2.5f), L(6.0f, 2.5f, 13.0f, 1.5f), L(13.0f, 1.5f, 13.0f, 11.0f),
                                 E(4.2f, 12.8f, 2.4f, 1.8f), E(11.2f, 11.3f, 2.4f, 1.8f), END };
static const float I_SPEAKER[] = { PF(6, 1.5f, 5.5f, 4.5f, 5.5f, 8.5f, 2.0f, 8.5f, 14.0f, 4.5f, 10.5f, 1.5f, 10.5f), W(1.3f),
                                   AR(8.5f, 8.0f, 3.2f, -50, 50), AR(8.5f, 8.0f, 5.8f, -50, 50), END };
static const float I_SPEAKER_OFF[] = { PF(6, 1.5f, 5.5f, 4.5f, 5.5f, 8.5f, 2.0f, 8.5f, 14.0f, 4.5f, 10.5f, 1.5f, 10.5f), W(1.5f),
                                       L(10.5f, 5.5f, 15.0f, 10.5f), L(15.0f, 5.5f, 10.5f, 10.5f), END };
static const float I_SEQ_CUT[] = { W(1.3f), C(4.2f, 12.0f, 2.3f), C(11.8f, 12.0f, 2.3f), W(1.5f), L(5.6f, 10.2f, 11.5f, 1.5f),
                                   L(10.4f, 10.2f, 4.5f, 1.5f), END };
static const float I_WAVEFORM[] = { W(1.4f), L(1.5f, 7.0f, 1.5f, 9.0f), L(4.0f, 4.0f, 4.0f, 12.0f), L(6.5f, 1.5f, 6.5f, 14.5f),
                                    L(9.0f, 5.0f, 9.0f, 11.0f), L(11.5f, 3.0f, 11.5f, 13.0f), L(14.0f, 6.5f, 14.0f, 9.5f), END };
static const float I_SOLO[] = { W(1.5f), AR(8.0f, 9.0f, 5.5f, 180, 360), RF(1.5f, 9.0f, 4.5f, 14.0f, 1.0f),
                                RF(11.5f, 9.0f, 14.5f, 14.0f, 1.0f), END };
// Camera (camera.h): the focus target, the aperture's blades, the eyedropper, the thirds, a sensor, a panorama and an
// orthographic projection
static const float I_CAM_FOCUS[] = { W(1.2f), C(8, 8, 6.2f), A(0.7f), C(8, 8, 3.2f), A(1.0f), W(1.5f), L(8, 0.8f, 8, 4.0f),
                                     L(8, 12.0f, 8, 15.2f), L(0.8f, 8, 4.0f, 8), L(12.0f, 8, 15.2f, 8), D(8, 8, 1.1f), END };
static const float I_CAM_APERTURE[] = { W(1.2f), C(8, 8, 6.6f), L(8, 1.4f, 11.2f, 9.0f), L(13.7f, 6.4f, 5.6f, 10.6f),
                                        L(11.3f, 13.7f, 4.6f, 6.0f), L(2.4f, 9.0f, 9.8f, 2.6f), L(4.6f, 13.6f, 12.4f, 11.2f), END };
static const float I_CAM_EYEDROPPER[] = { W(1.8f), L(2.5f, 13.5f, 9.0f, 7.0f), D(11.5f, 4.5f, 2.6f), W(1.3f), L(8.0f, 5.5f, 10.5f, 8.0f),
                                          A(0.6f), D(2.6f, 13.4f, 1.2f), END };
static const float I_CAM_GUIDES[] = { W(1.1f), R(1.0f, 2.5f, 15.0f, 13.5f, 0.6f), A(0.75f), L(5.7f, 2.5f, 5.7f, 13.5f),
                                      L(10.3f, 2.5f, 10.3f, 13.5f), L(1.0f, 6.2f, 15.0f, 6.2f), L(1.0f, 9.8f, 15.0f, 9.8f), END };
static const float I_CAM_SENSOR[] = { W(1.2f), R(1.5f, 3.0f, 14.5f, 13.0f, 0.8f), A(0.7f), RF(4.0f, 5.5f, 12.0f, 10.5f, 0.4f), END };
static const float I_CAM_PANO[] = { W(1.2f), E(8, 8, 6.8f, 6.8f), E(8, 8, 3.0f, 6.8f), L(1.2f, 8, 14.8f, 8), A(0.7f),
                                    L(2.2f, 4.6f, 13.8f, 4.6f), L(2.2f, 11.4f, 13.8f, 11.4f), END };
static const float I_CAM_ORTHO[] = { W(1.2f), R(1.5f, 4.5f, 9.5f, 12.5f, 0.3f), A(0.7f), R(6.5f, 2.0f, 14.5f, 10.0f, 0.3f), A(1.0f),
                                     L(1.5f, 4.5f, 6.5f, 2.0f), L(9.5f, 4.5f, 14.5f, 2.0f), L(9.5f, 12.5f, 14.5f, 10.0f), END };
// Rigging (session A2): a face, the rig panel's rows of buttons, a joystick, a marker on a dot, shape keys of a face
static const float I_RIG_FACE[] = { W(1.3f), E(8.0f, 8.0f, 5.8f, 7.0f), D(5.8f, 6.6f, 1.1f), D(10.2f, 6.6f, 1.1f), AR(8.0f, 9.0f, 3.0f, 30, 150), END };
static const float I_RIG_PANEL[] = { RF(1.0f, 1.5f, 7.3f, 4.5f, 0.8f), RF(8.7f, 1.5f, 15.0f, 4.5f, 0.8f), RF(1.0f, 6.5f, 15.0f, 9.5f, 0.8f),
                                     A(0.6f), RF(1.0f, 11.5f, 15.0f, 14.5f, 0.8f), END };
static const float I_FACE_CTRL[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 1.0f), A(0.5f), L(8.0f, 2.5f, 8.0f, 13.5f), L(2.5f, 8.0f, 13.5f, 8.0f),
                                     A(1.0f), D(10.5f, 5.5f, 2.2f), END };
static const float I_FACE_MARKER[] = { W(1.2f), C(8.0f, 8.0f, 5.5f), D(8.0f, 8.0f, 1.5f), L(8.0f, 0.8f, 8.0f, 4.0f), L(8.0f, 12.0f, 8.0f, 15.2f),
                                       L(0.8f, 8.0f, 4.0f, 8.0f), L(12.0f, 8.0f, 15.2f, 8.0f), END };
static const float I_FACE_KEYS[] = { W(1.2f), E(6.5f, 8.0f, 4.8f, 6.0f), D(4.8f, 6.5f, 0.9f), D(8.2f, 6.5f, 0.9f), AR(6.5f, 9.5f, 2.2f, 20, 160),
                                     W(1.5f), L(13.5f, 2.0f, 13.5f, 14.0f), D(13.5f, 6.0f, 1.8f), END };
// animation timeline (A1)
static const float I_REFRESH[] = { W(1.5f), AR(8, 8, 5.2f, 40, 330), PF(3, 13.6f, 2.8f, 14.0f, 8.0f, 9.2f, 6.2f), END };
// pipeline (P2): a chain link, reload, stacked layers
static const float I_PIPE_LINK[] = { W(1.4f), R(1.5f, 5.5f, 9.0f, 10.5f, 2.5f), R(7.0f, 5.5f, 14.5f, 10.5f, 2.5f), END };
static const float I_PIPE_RELOAD[] = { W(1.5f), AR(8.0f, 8.0f, 5.0f, 40, 330), PF(3, 13.6f, 3.2f, 13.8f, 8.0f, 9.4f, 6.2f), END };
static const float I_PIPE_LAYERS[] = { W(1.2f), PG(4, 2.0f, 5.0f, 8.0f, 2.0f, 14.0f, 5.0f, 8.0f, 8.0f), A(0.75f),
                                       PL(3, 2.0f, 8.0f, 8.0f, 11.0f, 14.0f, 8.0f), A(0.5f), PL(3, 2.0f, 11.0f, 8.0f, 14.0f, 14.0f, 11.0f), END };
// Burning, the wet layer and the terrain splashes (S4: burn.c, wetlayer.c, granular.c): a flame, a burning sheet with its
// curling glowing edge, a drop running down a surface, grains thrown up from a dent
static const float I_BURN[] = { PF(9, 8.0f, 1.0f, 11.0f, 5.5f, 13.0f, 9.5f, 12.5f, 12.5f, 10.0f, 15.0f, 6.0f, 15.0f, 3.5f, 12.5f,
                                   3.0f, 9.0f, 5.5f, 6.0f),
                                ER, PF(6, 8.0f, 7.0f, 10.0f, 10.0f, 10.0f, 12.5f, 8.0f, 14.0f, 6.0f, 12.5f, 6.0f, 10.0f), END };
static const float I_BURN_PAPER[] = { PF(6, 1.5f, 1.5f, 11.0f, 1.5f, 9.0f, 5.5f, 11.5f, 8.5f, 8.5f, 11.0f, 1.5f, 14.5f), A(0.7f),
                                      W(1.3f), PL(4, 11.0f, 1.5f, 13.5f, 4.0f, 12.0f, 8.0f, 14.5f, 11.0f), A(1.0f),
                                      D(12.5f, 4.8f, 1.1f), D(13.0f, 10.0f, 1.0f), END };
static const float I_WET_LAYER[] = { A(0.45f), RF(1.0f, 10.5f, 15.0f, 15.0f, 0.6f), A(1.0f),
                                     PF(7, 8.0f, 1.0f, 10.4f, 4.6f, 11.2f, 7.2f, 10.2f, 9.4f, 8.0f, 10.2f, 5.8f, 9.4f, 4.8f, 7.2f),
                                     A(0.7f), W(1.2f), L(2.5f, 12.5f, 6.5f, 12.5f), L(9.0f, 13.5f, 13.5f, 13.5f), END };
static const float I_TERRAIN_SPLASH[] = { PF(8, 0.5f, 12.0f, 4.0f, 11.5f, 6.0f, 13.5f, 10.0f, 13.5f, 12.0f, 11.5f, 15.5f, 12.0f, 15.5f,
                                             15.0f, 0.5f, 15.0f),
                                          D(3.5f, 7.5f, 1.1f), D(6.0f, 3.5f, 1.0f), D(10.0f, 3.0f, 1.0f), D(12.8f, 7.0f, 1.1f),
                                          A(0.6f), D(8.0f, 7.5f, 0.8f), D(1.8f, 3.5f, 0.6f), D(14.3f, 3.0f, 0.6f), END };
// Simulation nodes (S2): two nodes linked into a third, with a flame on it
static const float I_SIMNODES[] = { RF(0.8f, 1.5f, 5.8f, 5.5f, 1.0f), RF(0.8f, 10.5f, 5.8f, 14.5f, 1.0f), W(1.2f),
                                    L(5.8f, 3.5f, 9.0f, 7.0f), L(5.8f, 12.5f, 9.0f, 9.0f), R(9.0f, 5.0f, 15.2f, 11.0f, 1.0f), A(0.8f),
                                    PF(5, 12.1f, 5.8f, 13.8f, 8.4f, 13.0f, 10.2f, 11.2f, 10.2f, 10.4f, 8.4f), END };
// Motion tracking (clip_editor.c, T1): a film strip, a tracker (pattern in its search area), the solved camera over its
// points, the automatic tracking (a spark over a tracker), the reconstructed mesh and the render layers (stacked sheets)
static const float I_CLIP[] = { W(1.2f), R(1.5f, 2.5f, 14.5f, 13.5f, 1.0f), A(0.7f), L(4.5f, 2.5f, 4.5f, 13.5f),
                                L(11.5f, 2.5f, 11.5f, 13.5f), A(1.0f), D(3.0f, 4.5f, 0.6f), D(3.0f, 8.0f, 0.6f), D(3.0f, 11.5f, 0.6f),
                                D(13.0f, 4.5f, 0.6f), D(13.0f, 8.0f, 0.6f), D(13.0f, 11.5f, 0.6f), END };
static const float I_TRACKER[] = { W(1.0f), A(0.6f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.5f), A(1.0f), W(1.4f),
                                   R(5.0f, 5.0f, 11.0f, 11.0f, 0.4f), L(8.0f, 6.8f, 8.0f, 9.2f), L(6.8f, 8.0f, 9.2f, 8.0f), END };
static const float I_TRACK_SOLVE[] = { W(1.2f), R(4.0f, 8.5f, 10.5f, 14.0f, 0.8f), L(10.5f, 10.0f, 14.5f, 8.0f),
                                       L(14.5f, 8.0f, 14.5f, 14.5f), L(14.5f, 14.5f, 10.5f, 12.5f), D(2.5f, 2.5f, 1.0f),
                                       D(7.0f, 1.8f, 1.0f), D(12.0f, 3.5f, 1.0f), END };
static const float I_TRACK_AUTO[] = { W(1.3f), R(2.0f, 5.5f, 10.5f, 14.0f, 0.4f), L(6.25f, 8.5f, 6.25f, 11.0f),
                                      L(5.0f, 9.75f, 7.5f, 9.75f), W(1.4f), L(12.5f, 0.8f, 12.5f, 6.2f), L(9.8f, 3.5f, 15.2f, 3.5f),
                                      L(10.6f, 1.6f, 14.4f, 5.4f), L(14.4f, 1.6f, 10.6f, 5.4f), END };
static const float I_TRACK_RECON[] = { W(1.2f), L(1.5f, 13.5f, 6.0f, 4.0f), L(6.0f, 4.0f, 10.5f, 9.0f), L(10.5f, 9.0f, 14.5f, 2.5f),
                                       L(1.5f, 13.5f, 10.5f, 9.0f), L(10.5f, 9.0f, 14.5f, 14.0f), L(1.5f, 13.5f, 14.5f, 14.0f),
                                       L(6.0f, 4.0f, 14.5f, 2.5f), END };
static const float I_RENDER_LAYERS[] = { W(1.2f), PF(4, 8.0f, 1.5f, 14.5f, 4.5f, 8.0f, 7.5f, 1.5f, 4.5f), A(0.8f),
                                         L(1.5f, 8.0f, 8.0f, 11.0f), L(8.0f, 11.0f, 14.5f, 8.0f), A(0.6f),
                                         L(1.5f, 11.5f, 8.0f, 14.5f), L(8.0f, 14.5f, 14.5f, 11.5f), END };
// Rotoscoping (ui_roto.c): a closed shape with its points, a Bézier point with handles, a B-spline cage, a feathered
// edge, a tracked plane (corner pin), the magic wand of the automatic roto, a key on a shape
static const float I_ROTO[] = { W(1.3f), PG(5, 3.0f, 11.5f, 2.5f, 5.5f, 7.5f, 2.0f, 13.5f, 5.0f, 11.5f, 12.5f), A(1.0f),
                                D(3.0f, 11.5f, 1.4f), D(2.5f, 5.5f, 1.4f), D(7.5f, 2.0f, 1.4f), D(13.5f, 5.0f, 1.4f),
                                D(11.5f, 12.5f, 1.4f), END };
static const float I_ROTO_BEZIER[] = { W(1.4f), AR(8.0f, 14.0f, 9.0f, 215, 325), A(0.7f), W(1.1f), L(2.0f, 3.5f, 14.0f, 3.5f),
                                       A(1.0f), RF(6.5f, 3.5f, 9.5f, 6.5f, 0.3f), D(2.0f, 3.5f, 1.3f), D(14.0f, 3.5f, 1.3f), END };
static const float I_ROTO_BSPLINE[] = { W(1.0f), A(0.65f), PL(4, 1.5f, 13.5f, 4.5f, 2.5f, 11.5f, 2.5f, 14.5f, 13.5f), A(1.0f),
                                        W(1.5f), AR(8.0f, 12.0f, 6.0f, 200, 340), D(1.5f, 13.5f, 1.2f), D(4.5f, 2.5f, 1.2f),
                                        D(11.5f, 2.5f, 1.2f), D(14.5f, 13.5f, 1.2f), END };
static const float I_ROTO_FEATHER[] = { W(1.5f), C(8, 8, 4.0f), A(0.55f), W(1.0f), C(8, 8, 6.3f), A(0.3f), C(8, 8, 7.4f), END };
static const float I_ROTO_TRACK[] = { W(1.3f), PG(4, 2.0f, 4.0f, 13.0f, 2.0f, 14.5f, 13.0f, 3.0f, 14.0f), A(0.7f),
                                      L(2.0f, 4.0f, 14.5f, 13.0f), L(13.0f, 2.0f, 3.0f, 14.0f), A(1.0f), D(2.0f, 4.0f, 1.3f),
                                      D(13.0f, 2.0f, 1.3f), D(14.5f, 13.0f, 1.3f), D(3.0f, 14.0f, 1.3f), END };
static const float I_ROTO_AUTO[] = { W(1.8f), L(2.5f, 14.0f, 10.0f, 6.5f), W(1.2f), L(11.5f, 1.0f, 11.5f, 4.0f),
                                     L(11.5f, 6.5f, 11.5f, 9.5f), L(7.5f, 5.2f, 10.0f, 5.2f), L(13.0f, 5.2f, 15.5f, 5.2f),
                                     L(8.6f, 2.2f, 10.2f, 3.8f), L(14.4f, 2.2f, 12.8f, 3.8f), END };
static const float I_ROTO_KEY[] = { W(1.2f), A(0.6f), PG(5, 3.0f, 11.5f, 2.5f, 5.5f, 7.5f, 2.5f, 13.5f, 5.0f, 11.5f, 12.5f),
                                    A(1.0f), PF(4, 8.0f, 6.0f, 11.0f, 9.0f, 8.0f, 12.0f, 5.0f, 9.0f), END };
// Sky and rain (sky.h, rain.h): the sky with the sun and a cloud, the sun, a crescent moon, clouds, rain falling from a
// cloud, a drop, a puddle with rings
static const float I_SKY[] = { W(1.2f), E(4.5f, 4.5f, 2.2f, 2.2f), A(0.8f), RF(3.5f, 9.5f, 13.0f, 13.5f, 2.0f), A(1.0f),
                               D(7.0f, 9.5f, 2.6f), D(10.5f, 10.0f, 2.2f), END };
static const float I_SKY_SUN[] = { D(8, 8, 3.2f), W(1.2f), L(8, 1, 8, 3), L(8, 13, 8, 15), L(1, 8, 3, 8), L(13, 8, 15, 8),
                                   L(3, 3, 4.5f, 4.5f), L(11.5f, 11.5f, 13, 13), L(3, 13, 4.5f, 11.5f), L(11.5f, 4.5f, 13, 3), END };
static const float I_SKY_MOON[] = { PF(8, 9.5f, 1.5f, 6.0f, 2.8f, 3.6f, 6.0f, 3.6f, 10.0f, 6.0f, 13.2f, 9.5f, 14.5f, 7.2f, 11.0f,
                                       7.2f, 5.0f), END };
static const float I_SKY_CLOUDS[] = { D(5.5f, 9.5f, 3.0f), D(9.5f, 7.0f, 3.8f), D(12.0f, 10.0f, 2.6f), RF(3.0f, 9.5f, 14.5f, 12.5f, 1.5f), END };
static const float I_RAIN[] = { D(6.0f, 5.5f, 3.0f), D(10.0f, 4.5f, 3.2f), RF(3.0f, 4.5f, 13.5f, 8.0f, 1.5f), W(1.3f),
                                L(4.5f, 10.0f, 3.5f, 13.0f), L(8.0f, 10.0f, 7.0f, 13.0f), L(11.5f, 10.0f, 10.5f, 13.0f),
                                L(6.3f, 13.0f, 5.8f, 14.5f), L(9.8f, 13.0f, 9.3f, 14.5f), END };
static const float I_RAIN_DROP[] = { PF(9, 10.0f, 5.0f, 11.8f, 7.8f, 13.3f, 10.4f, 13.2f, 12.6f, 11.7f, 14.4f, 10.0f, 15.0f, 8.3f,
                                        14.4f, 6.8f, 12.6f, 6.7f, 10.4f), W(1.2f), L(3.0f, 1.5f, 4.5f, 6.5f), L(6.0f, 1.0f, 7.0f, 4.0f), END };
static const float I_RAIN_PUDDLE[] = { A(0.6f), E(8.0f, 11.5f, 7.0f, 3.0f), A(1.0f), W(1.1f), E(8.0f, 11.5f, 4.0f, 1.6f),
                                       E(8.0f, 11.5f, 1.8f, 0.7f), L(8.0f, 2.0f, 8.0f, 6.5f), END };
// a smaller bone with two motion arcs past its tip (the Bone Simulation tab)
static const float I_BONE_SIM[] = { PF(4, 3.0f, 13.0f, 4.0f, 9.6f, 10.0f, 6.0f, 6.4f, 12.0f), D(3.0f, 13.0f, 1.5f), D(10.0f, 6.0f, 1.2f),
                                    W(1.2f), PL(3, 12.0f, 10.0f, 13.8f, 7.4f, 14.2f, 4.2f), A(0.6f),
                                    PL(3, 6.2f, 3.8f, 9.0f, 1.9f, 12.4f, 1.8f), END };
// The Animation Timeline's toolbar (0.19): keys pushed left / right, a key set on a curve, a gap opened / closed between
// two keys, a curve losing keys, keys on twos, a rotation filter, a range stretched, keys staggered per target, waves
// delayed down a chain, the pasted pose (plain and mirrored), a locator baked back to keys, markers (and a character's)
// Voxel fluids (voxel_fluid.h): water in blocks (a falling block over a pool of two), gas blocks fading as they rise, a
// source block over the water it makes, a solid block of bricks
static const float I_VOX_LIQUID[] = { RF(1.5f, 8.5f, 7.6f, 14.5f, 0.3f), RF(8.4f, 9.5f, 14.5f, 14.5f, 0.3f), A(0.6f),
                                      RF(1.5f, 2.0f, 7.6f, 7.7f, 0.3f), END };
static const float I_VOX_GAS[] = { A(0.35f), RF(9.0f, 1.0f, 14.5f, 6.5f, 0.3f), A(0.6f), RF(2.0f, 4.5f, 7.5f, 10.0f, 0.3f), A(0.95f),
                                   RF(6.0f, 9.5f, 11.5f, 15.0f, 0.3f), END };
static const float I_VOX_SOURCE[] = { W(1.3f), R(4.5f, 1.5f, 11.5f, 8.0f, 0.3f), L(8.0f, 8.0f, 8.0f, 10.0f), A(0.8f),
                                      RF(1.5f, 10.5f, 14.5f, 14.8f, 0.3f), END };
static const float I_VOX_OBSTACLE[] = { W(1.3f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.4f), L(1.5f, 6.0f, 14.5f, 6.0f), L(1.5f, 10.5f, 14.5f, 10.5f),
                                        L(8.0f, 1.5f, 8.0f, 6.0f), L(5.0f, 6.0f, 5.0f, 10.5f), L(11.0f, 6.0f, 11.0f, 10.5f),
                                        L(8.0f, 10.5f, 8.0f, 14.5f), END };
// The modeling and topology icons in two tones (MR-A): selection modes, Edit Mode tools, hard surface, merging,
// booleans, quick modifiers, retopology and the mesh primitives.
#include "icons_modeling.inc"
#include "icons_animation.inc" // the animation icons in two tones (MR-A)

// AN-D: the drawover's arrow and text tools (one color: they are drawing modes, not actions)
static const float I_AN_ARROW[] = { W(1.6f), L(2.5f, 13.5f, 13.0f, 3.0f), PF(3, 14.5f, 1.5f, 13.6f, 7.8f, 8.2f, 2.4f), END };
static const float I_AN_TEXT[] = { W(1.8f), L(3.0f, 3.0f, 13.0f, 3.0f), L(8.0f, 3.0f, 8.0f, 14.0f), W(1.2f), L(5.5f, 14.0f, 10.5f, 14.0f), END };
// MC11: the Mocap tab and its six steps (a figure with markers, the sources, two sounds lined up, cameras around the actor,
// the tracked points in a frame, a noisy line made smooth, the motion going onto a character) and the live sources
static const float I_MOCAP[] = { W(1.4f), C(8, 3, 1.7f), L(8, 4.8f, 8, 9.5f), L(8, 6.2f, 3.5f, 8.5f), L(8, 6.2f, 12.5f, 4.2f),
                                 L(8, 9.5f, 5, 14.3f), L(8, 9.5f, 11.5f, 14), D(3.5f, 8.5f, 1.1f), D(12.5f, 4.2f, 1.1f),
                                 D(5, 14.3f, 1.1f), D(11.5f, 14, 1.1f), END };
static const float I_MOCAP_SOURCES[] = { W(1.3f), R(1.5f, 2.5f, 11.5f, 10.0f, 1.0f), PF(3, 5.0f, 4.5f, 9.0f, 6.25f, 5.0f, 8.0f), W(1.6f),
                                         L(12.5f, 9.0f, 12.5f, 15.0f), L(9.5f, 12.0f, 15.5f, 12.0f), END };
static const float I_MOCAP_SYNC[] = { W(1.2f), L(2, 4, 2, 5), L(4, 2.5f, 4, 6.5f), L(6, 3.5f, 6, 5.5f), L(10, 3, 10, 6), L(12, 4, 12, 5),
                                      L(14, 3.5f, 14, 5.5f), L(2, 11, 2, 12), L(4, 10, 4, 13), L(6, 9.5f, 6, 13.5f), L(10, 10.5f, 10, 12.5f),
                                      L(12, 9.5f, 12, 13.5f), L(14, 11, 14, 12), W(1.6f), L(8, 1, 8, 15), END };
static const float I_MOCAP_CALIB[] = { W(1.3f), C(8, 6.4f, 1.3f), L(8, 7.7f, 8, 10.8f), L(6.3f, 9.0f, 9.7f, 9.0f),
                                       PF(3, 1.0f, 6.3f, 1.0f, 9.7f, 4.0f, 8.0f), PF(3, 15.0f, 6.3f, 15.0f, 9.7f, 12.0f, 8.0f),
                                       PF(3, 6.3f, 1.0f, 9.7f, 1.0f, 8.0f, 3.6f), A(0.5f), E(8, 8, 5.2f, 5.2f), END };
static const float I_MOCAP_TRACK[] = { W(1.2f), PL(3, 1.5f, 4.5f, 1.5f, 1.5f, 4.5f, 1.5f), PL(3, 11.5f, 1.5f, 14.5f, 1.5f, 14.5f, 4.5f),
                                       PL(3, 1.5f, 11.5f, 1.5f, 14.5f, 4.5f, 14.5f), PL(3, 11.5f, 14.5f, 14.5f, 14.5f, 14.5f, 11.5f),
                                       W(1.1f), L(8, 5, 8, 9), L(8, 6, 5.5f, 8), L(8, 6, 10.5f, 8), L(8, 9, 6.5f, 12), L(8, 9, 9.5f, 12),
                                       D(8, 4, 1.2f), D(5.5f, 8, 0.9f), D(10.5f, 8, 0.9f), D(6.5f, 12, 0.9f), D(9.5f, 12, 0.9f), END };
static const float I_MOCAP_CLEAN[] = { W(1.3f), PL(5, 1.0f, 10.0f, 2.5f, 7.5f, 3.5f, 11.0f, 5.0f, 8.0f, 6.5f, 10.5f),
                                       AR(10.5f, 12.0f, 4.0f, 200, 340), W(1.2f), L(12, 1, 12, 6), L(9.5f, 3.5f, 14.5f, 3.5f), END };
static const float I_MOCAP_APPLY[] = { W(1.3f), C(3.5f, 3.5f, 1.4f), L(3.5f, 5, 3.5f, 9.5f), L(1.5f, 6.5f, 5.5f, 6.5f),
                                       L(3.5f, 9.5f, 2.0f, 13.5f), L(3.5f, 9.5f, 5.0f, 13.5f), L(7.0f, 8.0f, 11.5f, 8.0f),
                                       PF(3, 11.0f, 5.8f, 14.5f, 8.0f, 11.0f, 10.2f), END };
static const float I_MOCAP_WEBCAM[] = { W(1.3f), C(8, 6.5f, 5.0f), D(8, 6.5f, 2.0f), L(8, 11.5f, 8, 14), L(4.5f, 14.5f, 11.5f, 14.5f), END };
static const float I_MOCAP_PHONE[] = { W(1.3f), R(4.5f, 1.5f, 11.5f, 14.5f, 1.6f), L(7.0f, 3.4f, 9.0f, 3.4f), D(8.0f, 12.4f, 0.8f), END };
static const float* const PROGRAMS[ICON_COUNT] = { TL_ICON_LIST(TL_ICON_PROG) };
#undef TL_ICON_PROG

#define TL_ICON_NAME(name) #name,
static const char* const NAMES[ICON_COUNT] = { TL_ICON_LIST(TL_ICON_NAME) };
#undef TL_ICON_NAME

const char* icon_name(IconId id) {
    return (id >= 0 && id < ICON_COUNT) ? NAMES[id] : "?";
}

static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    float t = len2 > 1e-9f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float cx = ax + dx * t - px, cy = ay + dy * t - py;
    return sqrtf(cx * cx + cy * cy);
}

static bool in_polygon(float px, float py, const float* pts, int n) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = pts[i * 2], yi = pts[i * 2 + 1], xj = pts[j * 2], yj = pts[j * 2 + 1];
        if ((yi > py) != (yj > py) && px < (xj - xi) * (py - yi) / (yj - yi) + xi) in = !in;
    }
    return in;
}

// Signed distance to a rounded rectangle (negative inside).
static float rrect_sdf(float px, float py, float x0, float y0, float x1, float y1, float r) {
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    float hx = (x1 - x0) * 0.5f - r, hy = (y1 - y0) * 0.5f - r;
    float qx = fabsf(px - cx) - hx, qy = fabsf(py - cy) - hy;
    float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
    float inside = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (inside < 0.0f ? inside : 0.0f) - r;
}

// Coverage (0..1) of one sample point for one layer of the program (0 = base, 1 = accent). grow > 0 widens every painted
// shape by that much (the accent's knockout: the base is cleared around the accent so the two tones stay apart).
static float eval(const float* p, float x, float y, int layer, float grow) {
    float value = 0.0f, width = 1.2f, alpha = 1.0f;
    bool erase = false;
    int cur = 0;
    for (;;) {
        int op = (int)*p++;
        bool hit = false, mine = cur == layer;
        float g = erase ? 0.0f : grow;
        float hw = width * 0.5f + g;
        switch (op) {
        case OP_END: return value;
        case OP_W: width = *p++; continue;
        case OP_A: alpha = *p++; continue;
        case OP_ERASE: erase = true; continue;
        case OP_PAINT: erase = false; continue;
        case OP_HI: cur = 1; erase = false; continue;
        case OP_LO: cur = 0; erase = false; continue;
        case OP_LINE:
            hit = mine && seg_dist(x, y, p[0], p[1], p[2], p[3]) <= hw;
            p += 4;
            break;
        case OP_PLINE:
        case OP_PGON: {
            int n = (int)*p++;
            int segs = op == OP_PGON ? n : n - 1;
            for (int i = 0; mine && i < segs && !hit; i++) {
                int j = (i + 1) % n;
                hit = seg_dist(x, y, p[i * 2], p[i * 2 + 1], p[j * 2], p[j * 2 + 1]) <= hw;
            }
            p += n * 2;
            break;
        }
        case OP_PFILL: {
            int n = (int)*p++;
            if (mine) {
                hit = in_polygon(x, y, p, n);
                for (int i = 0; g > 0.0f && i < n && !hit; i++) {
                    int j = (i + 1) % n;
                    hit = seg_dist(x, y, p[i * 2], p[i * 2 + 1], p[j * 2], p[j * 2 + 1]) <= g;
                }
            }
            p += n * 2;
            break;
        }
        case OP_CIRC:
        case OP_DISC: {
            float d = sqrtf((x - p[0]) * (x - p[0]) + (y - p[1]) * (y - p[1]));
            hit = mine && (op == OP_DISC ? d <= p[2] + g : fabsf(d - p[2]) <= hw);
            p += 3;
            break;
        }
        case OP_ARC: {
            if (mine) {
                float dx = x - p[0], dy = y - p[1], d = sqrtf(dx * dx + dy * dy);
                float a0 = p[3], a1 = p[4];
                float ang = atan2f(dy, dx) * 57.29578f;
                while (ang < a0) ang += 360.0f;
                while (ang >= a0 + 360.0f) ang -= 360.0f;
                if (ang <= a1 && fabsf(d - p[2]) <= hw) hit = true;
                for (int k = 0; k < 2 && !hit; k++) { // round caps
                    float a = (k ? a1 : a0) * 0.017453293f;
                    float ex = p[0] + cosf(a) * p[2], ey = p[1] + sinf(a) * p[2];
                    hit = (x - ex) * (x - ex) + (y - ey) * (y - ey) <= hw * hw;
                }
            }
            p += 5;
            break;
        }
        case OP_RECT:
        case OP_RECTF: {
            if (mine) {
                float d = rrect_sdf(x, y, p[0], p[1], p[2], p[3], p[4]);
                hit = op == OP_RECTF ? d <= g : fabsf(d) <= hw;
            }
            p += 5;
            break;
        }
        case OP_ELL: {
            if (mine) {
                float dx = (x - p[0]) / p[2], dy = (y - p[1]) / p[3];
                float k = sqrtf(dx * dx + dy * dy);
                float gx = dx / p[2], gy = dy / p[3], gl = sqrtf(gx * gx + gy * gy);
                float d = gl > 1e-6f ? (k - 1.0f) * k / gl : 1e9f;
                hit = fabsf(d) <= hw;
            }
            p += 4;
            break;
        }
        default: return value; // malformed program
        }
        if (hit) value = erase ? 0.0f : (alpha > value ? alpha : value);
    }
}

// Walks a program's opcodes: true when it draws an accent layer.
static bool prog_has_accent(const float* p) {
    for (;;) {
        int op = (int)*p++;
        switch (op) {
        case OP_END: return false;
        case OP_HI: return true;
        case OP_W: case OP_A: p += 1; break;
        case OP_LINE: case OP_ELL: p += 4; break;
        case OP_PLINE: case OP_PGON: case OP_PFILL: p += 1 + 2 * (int)p[0]; break;
        case OP_CIRC: case OP_DISC: p += 3; break;
        case OP_ARC: case OP_RECT: case OP_RECTF: p += 5; break;
        case OP_ERASE: case OP_PAINT: case OP_LO: break;
        default: return false;
        }
    }
}

bool icon_has_accent(IconId id) { return id > ICON_NONE && id < ICON_COUNT && prog_has_accent(PROGRAMS[id]); }

// The gap kept between the accent and the base (grid units: 0.75 px at 16 px, scaled with the icon).
#define ICON_KNOCKOUT 0.75f

int icon_rasterize2(IconId id, int size, uint8_t* base, uint8_t* accent, int stride) {
    if (id < 0 || id >= ICON_COUNT || size <= 0) return 0;
    const float* prog = PROGRAMS[id];
    bool two = prog_has_accent(prog);
    const int ss = 4;
    float k = 16.0f / (float)size;
    int filled = 0;
    for (int py = 0; py < size; py++) {
        for (int px = 0; px < size; px++) {
            float acc_b = 0.0f, acc_a = 0.0f;
            for (int sy = 0; sy < ss; sy++)
                for (int sx = 0; sx < ss; sx++) {
                    float x = ((float)px + ((float)sx + 0.5f) / ss) * k, y = ((float)py + ((float)sy + 0.5f) / ss) * k;
                    float b = eval(prog, x, y, 0, 0.0f);
                    if (two) {
                        float a = eval(prog, x, y, 1, 0.0f);
                        if (b > 0.0f) b *= 1.0f - eval(prog, x, y, 1, ICON_KNOCKOUT);
                        if (accent) acc_a += a;
                        else if (a > b) b = a; // one coverage: the two layers together
                    }
                    acc_b += b;
                }
            int vb = (int)(acc_b / (ss * ss) * 255.0f + 0.5f), va = (int)(acc_a / (ss * ss) * 255.0f + 0.5f);
            base[py * stride + px] = (uint8_t)(vb > 255 ? 255 : vb);
            if (accent) accent[py * stride + px] = (uint8_t)(va > 255 ? 255 : va);
            if (vb || va) filled++;
        }
    }
    return filled;
}

int icon_rasterize(IconId id, int size, uint8_t* alpha, int stride) { return icon_rasterize2(id, size, alpha, NULL, stride); }

uint32_t icon_accent_color(uint32_t tint) {
    int r = (int)(tint & 0xff), g = (int)((tint >> 8) & 0xff), b = (int)((tint >> 16) & 0xff);
    uint32_t a = tint & 0xff000000u;
    float lum = (0.2126f * r + 0.7152f * g + 0.0722f * b) / 255.0f;
    uint32_t rgb;
    if (r >= 250 && g >= 250 && b >= 250) rgb = 0x6ec8ffu;      // on a selected (blue) button: amber (ABGR: ff c8 6e)
    else if (lum >= 0.5f) rgb = 0x2a8effu;                         // light icons on a dark theme: orange (ff 8e 2a)
    else if (lum >= 0.2f) rgb = 0x2c6ad0u;                         // dimmed (disabled) icons: muted orange (d0 6a 2c)
    else rgb = 0x0058d2u;                                          // dark icons on a light theme: deep orange (d2 58 00)
    return a | rgb;
}
