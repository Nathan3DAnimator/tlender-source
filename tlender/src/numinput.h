// Typing values during a modal transform (G / R / S, a manipulator drag), as Blender's NumInput: digits go into the
// value being typed, Tab moves to the next one (Ctrl+Tab back), Backspace deletes (Ctrl: the whole value), '-' flips
// the sign, '/' inverts it (1/x); '=' or '*' switch to the full expression mode, where anything goes into the text
// ("2*pi", "1m+30cm", "sqrt(2)") and X / Y / Z don't constrain. Typing '+', '(' or another operator in the simple mode
// also switches. While something is typed the values replace the mouse; values not typed are 0 (move), 1 (scale).
// Pure state: view3d_numinput.c applies it to the transform, input.c feeds the keys.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "num_expr.h"

#define NUMINPUT_MAX 3
#define NUMINPUT_LEN 64

typedef struct NumInput {
    bool active;               // something was typed
    bool expr;                 // full expression mode
    int idx;                   // the value being typed
    int count;                 // how many values the transform takes now (1..3)
    char str[NUMINPUT_MAX][NUMINPUT_LEN];
    bool neg[NUMINPUT_MAX];    // '-' flipped it (simple mode)
    bool inv[NUMINPUT_MAX];    // '/' inverted it (simple mode)
    NumUnit unit;              // the unit plain numbers are in (meters for moves, degrees for rotations)
} NumInput;

void numinput_reset(NumInput* n, int count, NumUnit unit);
// The transform takes another number of values (a constraint changed); what was typed stays.
void numinput_set_count(NumInput* n, int count);
// A typed character (UTF-32). True when it was taken (it then doesn't go to the keymap: X / Y / Z in the expression mode).
bool numinput_char(NumInput* n, unsigned int c);
bool numinput_backspace(NumInput* n, bool all);
void numinput_tab(NumInput* n, bool back);
// The keys X / Y / Z, G / R / S... go to the transform only outside the expression mode.
static inline bool numinput_wants_letters(const NumInput* n) { return n->active && n->expr; }
// The value i: false when it wasn't typed or doesn't evaluate (err, may be NULL).
bool numinput_value(const NumInput* n, int i, double* out, char* err, size_t err_cap);
bool numinput_typed(const NumInput* n, int i);
// The value i as the header shows it: "[2|]" for the one being typed, its text or "0" for the others; "-" and "1/"
// around it when flipped or inverted.
void numinput_text(const NumInput* n, int i, char* out, size_t cap);
