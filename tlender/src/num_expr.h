// Math in number fields and in the modal's typed values, as in Blender: "2*3", "1m + 30cm", "90/4", "sqrt(2)",
// "1ft 6in", "45d", "pi/2 rad". The text goes through Blender's unit replacement (a number followed by a unit becomes
// number * factor, two quantities side by side are added: "1m 30cm" = 1.3 m) and then the driver expression compiler
// (rig_expr.c: Python's precedence, the math functions, pi, `frame`). Plain numbers are in the field's unit (a field
// that shows "%.3f mm" reads "2" as 2 mm and "2cm" as 20 mm). No ImGui here: the tests use it directly.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum NumUnitKind {
    NUMU_NONE = 0, // no units accepted (counts, factors, pixels, percentages)
    NUMU_LENGTH,   // base: meter
    NUMU_ANGLE,    // base: degree (the fields show degrees; "rad" converts)
    NUMU_TIME,     // base: second
    NUMU_MASS,     // base: kilogram
    NUMU_VELOCITY, // base: meter per second
    NUMU_KIND_COUNT
} NumUnitKind;

// The unit a field shows: the value on screen = the base quantity / scale.
typedef struct NumUnit {
    int kind;
    double scale;
} NumUnit;

// The unit of a printf format, from the text after the conversion: "%.3f m" length (scale 1), "%.2f mm" length
// (0.001), "%.1f°" angle, "%.3f s" / "%.1f ms" time, "%.3f kg" mass, "%.3f m/s" velocity; anything else NUMU_NONE.
NumUnit num_unit_from_format(const char* fmt);
NumUnit num_unit(int kind, double scale);

// The unit replacement: text -> a Python-like expression without units, in the field's unit. False with a message
// in err when a unit is unknown or of another kind ("2kg" in a length field).
bool num_expr_units(const char* text, NumUnit u, char* out, size_t cap, char* err, size_t err_cap);

// Evaluates text (units, then the expression) in the field's unit. frame: what `frame` reads. False with a message on
// a syntax or domain error (the field keeps its value, as in Blender).
bool num_expr_eval(const char* text, NumUnit u, float frame, double* value, char* err, size_t err_cap);

// "#expr" typed in a field: Blender's quick driver. True when text starts with '#' (spaces before it allowed); *expr
// gets the expression after it (trimmed).
bool num_expr_is_driver(const char* text, const char** expr);
