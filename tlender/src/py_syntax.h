// Syntax colors of Python for the Text Editor and the Console (plan item M1c): a line cut in spans by kind. A string
// in triple quotes goes on over lines, so each line takes the state the one before left. Pure (no ImGui).
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum PySpanKind {
    PYS_PLAIN = 0,
    PYS_KEYWORD,   // def, if, import...
    PYS_BUILTIN,   // print, len, range..., and True / False / None
    PYS_STRING,
    PYS_NUMBER,
    PYS_COMMENT,
    PYS_DEFNAME,   // the name after def / class
    PYS_DECORATOR,
    PYS_KIND_COUNT
} PySpanKind;

typedef struct PySpan {
    int start, len; // bytes in the line
    int kind;       // PySpanKind
} PySpan;

// State between lines: 0, or inside a triple-quoted string (PYS_IN_TRIPLE_SINGLE: ''', PYS_IN_TRIPLE_DOUBLE: """).
enum { PYS_STATE_NONE = 0, PYS_IN_TRIPLE_SINGLE = 1, PYS_IN_TRIPLE_DOUBLE = 2 };

// The spans of one line (len bytes, no line break), in order and covering it all. Returns how many (at most cap);
// *state is read and left for the next line.
int py_syntax_line(const char* line, int len, int* state, PySpan* out, int cap);
// The word (letters, digits, _ and .) that ends at byte `at` of text: where it starts. For the completion.
int py_word_start(const char* text, int at);
