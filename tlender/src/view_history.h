// The 3D view's own undo (plan item MI27; Maya's [ and ]): the places the view settled on, to go back and forward
// through them. Apart from the scene's undo: a view change never enters it. Pure data (no ImGui).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "math3d.h"

typedef struct ViewState {
    vec3 target;
    float dist, yaw, pitch;
    bool ortho;
} ViewState;

#define VIEW_HISTORY_MAX 64
typedef struct ViewHistory {
    ViewState items[VIEW_HISTORY_MAX];
    int count;
    int at; // the state the view is on, -1 when empty
} ViewHistory;

void view_history_clear(ViewHistory* h);
bool view_state_same(const ViewState* a, const ViewState* b); // within a hair: the same place
// The view settled on a state: it goes after the current one (what could be redone is dropped; the oldest leaves when
// the list is full). The same place as the current one is not recorded again. True when it was recorded.
bool view_history_push(ViewHistory* h, const ViewState* s);
// One step back / forward: the state to go to in *out. False at the end of the list.
bool view_history_undo(ViewHistory* h, ViewState* out);
bool view_history_redo(ViewHistory* h, ViewState* out);

// File > Save Incremental (Blender's, Maya's Increment and Save): the next name of a file. A number at the end of the
// name grows keeping its digits ("cena_007.tlend" -> "cena_008.tlend", "v9.tlend" -> "v10.tlend"); a name without one
// gets "_001" ("cena.tlend" -> "cena_001.tlend"). Only the name changes: the folder and the extension stay.
void path_increment(const char* path, char* out, size_t cap);
