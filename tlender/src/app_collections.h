// Collections in the app (collection.h does the work): Move to Collection (M), Link to Collection (Shift+M), New
// Collection (Ctrl+G), the Outliner's operations on collections and Add > Collection Instance. Every operation is one
// undo step.
#pragma once
#include "app.h"

typedef struct CollUi {
    bool open_menu;      // M / Shift+M: the menu at the mouse next frame
    bool link;           // the menu links (Shift+M) instead of moving (M)
    bool new_prompt;     // the menu's "New Collection" asks for a name
    char new_name[64];
    int new_parent;      // where the new collection goes
} CollUi;

// The selected objects (Object Mode) only in collection c (move), or also there (link)
void app_coll_move_selected(App* app, int c, bool link);
// A new collection under parent with the selected objects (Ctrl+G: also in their other collections; move: only there)
int app_coll_new_with_selected(App* app, int parent, const char* name, bool move);
int app_coll_new(App* app, int parent);        // an empty one (the Outliner's New), made active
void app_coll_delete(App* app, int c, bool hierarchy); // Delete / Delete Hierarchy (its objects deleted too)
void app_coll_select_objects(App* app, int c, bool deselect); // Select / Deselect Objects
// Add > Collection Instance (and the Outliner's Instance to Scene): an empty at the 3D cursor instancing c
int app_coll_add_instance(App* app, int c);
// Exclude / the eye / the other flags changed: the visibility and one undo step
void app_coll_flags_changed(App* app, const char* label);
CollUi* app_coll_ui(App* app); // created on first use
// M / Shift+M: the menu at the mouse next frame (Object Mode, something selected)
void app_coll_open_menu(App* app, bool link);
// Blender's Duplicate Collection (the objects copied into the new tree) and Duplicate Linked (the same objects): the
// copy right after c, selected and active. Returns its index, -1.
int app_coll_duplicate(App* app, int c, bool linked);
// The Outliner's Delete (X): the selected collections (their objects move to the parents) and the selected objects
void app_outliner_delete(App* app);
