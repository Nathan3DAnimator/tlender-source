// The command line and the command history (plan item MI16; Maya's Command Line and "Echo All Commands"). A typed
// text becomes a keymap action: by its id ("GROUP", "file save"), by its name in the interface, or by a name another
// program gives it (the aliases of the command search, cmd_alias.h). The history keeps the last commands that ran, by
// whatever way. Pure data (no ImGui); ui_cmd_line.c draws the strip.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define CMD_MATCH_MAX 6
typedef struct CmdMatch {
    int count;                     // the commands the text names (the first CMD_MATCH_MAX kept)
    int candidates[CMD_MATCH_MAX]; // KmAction
} CmdMatch;

enum { CMD_RESOLVE_NONE = -1, CMD_RESOLVE_AMBIGUOUS = -2 };
// The action a text names: its id (any case, "_" or spaces), else the one command whose name or alias is the text,
// else the one whose name or alias has every word of it. Only the commands that work over the 3D view or anywhere
// (not the modal keys, nor the keys of other editors). CMD_RESOLVE_NONE when nothing matches, CMD_RESOLVE_AMBIGUOUS
// when more than one does (out lists them); out may be NULL.
int cmd_line_resolve(const char* text, CmdMatch* out);
bool cmd_line_action_ok(int action); // a command the line can run

// The history: the last CMD_HISTORY_MAX commands. source: 'm' a menu, a button or the search, 'c' the command line,
// 'k' a key (only with "echo all" on). id: the action's id or the path of a menu item; label: its name shown.
#define CMD_HISTORY_MAX 200
void cmd_history_add(char source, const char* id, const char* label);
int cmd_history_count(void);
const char* cmd_history_line(int index); // 0 the oldest; "" out of range
unsigned cmd_history_serial(void);       // grows with every line added (a list scrolls to the end when it changes)
void cmd_history_clear(void);
