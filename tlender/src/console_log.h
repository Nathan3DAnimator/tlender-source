// The Python Console's memory (plan item M1c): the lines shown (what was typed, what came out, the errors) and the
// history of what was typed (Up / Down). One console for the program. Pure (no ImGui).
#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { CONSOLE_INPUT = 0, CONSOLE_OUTPUT, CONSOLE_ERROR, CONSOLE_INFO };
#define CONSOLE_LINES_MAX 2000   // the oldest lines go away
#define CONSOLE_HISTORY_MAX 200

typedef struct ConsoleLine {
    int kind;      // CONSOLE_*
    bool more;     // CONSOLE_INPUT: a continuation line ("..." instead of ">>>")
    char* text;
} ConsoleLine;

int console_line_count(void);
const ConsoleLine* console_line(int index); // 0 the oldest
// Adds text, one entry per line of it (a final line break adds no empty line).
void console_add(int kind, const char* text, bool more);
void console_clear(void);
unsigned console_revision(void); // bumped when lines change (the view scrolls to the end)

void console_history_add(const char* line); // empty lines and a repeat of the last one are not kept
int console_history_count(void);
const char* console_history(int back);      // 1 the last typed, 2 the one before...; NULL past the ends
