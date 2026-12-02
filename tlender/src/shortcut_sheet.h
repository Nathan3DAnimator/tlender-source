// The printable shortcut sheet (plan item MI48): an A4 PDF of the keymap in use. The first page has the keyboard
// with what each key does by itself in the 3D view, then a table of the commands with their keys; with a profile that
// is not Tlender's own, the table has two columns of keys: in the profile ("No Maya") and in Tlender's default
// ("No Tlender"). The PDF is written here, without a library: the standard Helvetica, lines and text. Pure (no ImGui).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "keymap.h"

// The commands the sheet lists: the ones that work in the 3D view or anywhere and have a key in km (or in base, when
// given). out may be NULL to count.
int shortcut_sheet_actions(const Keymap* km, const Keymap* base, int* out, int cap);
// The command a key does by itself (no modifier) in the 3D view, -1: the window's and the view's commands first, then
// the object's, the Edit Mode's and the mesh's.
int shortcut_sheet_key_action(const Keymap* km, int key);
// Writes the sheet. profile: the profile's name ("Maya"); base: Tlender's default keymap for the second column, NULL
// for one column. False (and why in err) when the file can't be written.
bool shortcut_sheet_pdf(const char* path, const char* profile, const Keymap* km, const Keymap* base, char* err, size_t err_cap);
