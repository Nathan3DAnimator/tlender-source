// Merging in the app (app_merge.c; mesh_merge.h does the work): the M menu, Merge by Distance with a live preview,
// Target Weld, Auto Merge after a transform, Join (Ctrl+J), Merge Meshes, and the Adjust Last Operation panel of these.
#pragma once
#include "app.h"
#include "mesh_merge.h"

// The interactive tools (one at a time; each owns the mouse and keyboard while it runs).
typedef enum MergeModal {
    MERGE_MODAL_NONE = 0,
    MERGE_MODAL_DISTANCE, // By Distance: the mouse sets the distance, the vertices that merge show
    MERGE_MODAL_TARGET,   // Target Weld: drag a vertex (or an edge) onto another, release to weld it there
    MERGE_MODAL_MESHES    // Merge Meshes: the selected objects joined, the seams between them welded (preview first)
} MergeModal;

// What the Adjust Last Operation panel can run again (undo, then the operation with the new settings).
typedef enum MergeRedo { MERGE_REDO_NONE = 0, MERGE_REDO_MERGE, MERGE_REDO_DISTANCE, MERGE_REDO_JOIN, MERGE_REDO_MESHES } MergeRedo;

typedef struct MergeUi {
    // the selection history of the edited mesh (clicked vertices, oldest first): At First / At Last
    const Mesh* hist_mesh;
    uint32_t* hist;
    uint32_t hist_count, hist_cap;
    // settings, for the session
    MergeOptions merge;
    MergeDistOptions dist;
    MergeSeamOptions seams;  // Merge Meshes
    bool join_weld;          // Join: weld the open borders that meet
    float join_dist;
    bool join_boundary;
    bool open_menu;          // M: the menu at the mouse next frame
    // the running tool
    int modal;               // MergeModal
    float x0, y0, d0, wpp;   // where it started, the distance then, world units per pixel at the selection
    float cur;               // the distance shown
    bool solved;
    float solved_dist;
    MergeVertexSet vs;
    MergeFinder* finder;
    uint32_t* target;        // per vertex of the mesh (or of the preview)
    vec3* fin;
    uint8_t* mark;           // scratch (vertex count)
    uint32_t count;          // vertices of target / fin
    uint32_t merged, groups; // vertices that merge, into how many
    double solve_ms;
    Mesh preview;            // Merge Meshes: the joined mesh (active object's space), never in the scene
    uint32_t* part;
    bool preview_ok;
    mat4 preview_world;
    MergePreview draw;       // what the renderer draws of the plan (serial bumped per solve)
    // Target Weld
    bool tw_drag;
    int tw_kind;             // SelectMode of the source: vertex or edge
    int tw_src, tw_hover;
    // Adjust Last Operation
    int redo;                // MergeRedo
    int redo_undo_pos;       // the undo step it made (the panel shows while it is the current one)
    int redo_mode;           // ObjectMode it ran in
    char redo_report[96];
    bool redo_open;
} MergeUi;

MergeUi* app_merge_ui(App* app); // created on first use
void app_merge_free(App* app);

// Selection history (input.c): a click on vertex vert (-1: empty space) in vertex select mode; extend = Shift.
void app_merge_select_history(App* app, int vert, bool extend);
void app_merge_history_clear(App* app);
// The first and last selected vertices of the history (both false: none).
bool app_merge_history(App* app, uint32_t* first, uint32_t* last);

void app_merge_open_menu(App* app); // M
void app_merge(App* app, int type); // MergeType, with the session's options; one undo step
void app_merge_by_distance(App* app); // with the session's distance (no preview)
void app_merge_distance_modal(App* app);
void app_merge_target_weld(App* app);
void app_join(App* app);            // Ctrl+J
void app_merge_meshes_modal(App* app);
// Auto Merge after a confirmed transform in Edit Mode (app_transform_end), before its undo step.
void app_merge_after_transform(App* app);
void app_auto_merge_toggle(App* app);

// The tools' input (input.c, before anything else): true while one runs (it took the mouse and keys).
bool app_merge_modal_input(App* app, float mx, float my, bool hover);
bool app_merge_modal_running(const App* app);
// The plan of the running Merge by Distance / Merge Meshes for the renderer (EditOverlay.merge), NULL.
const MergePreview* app_merge_preview(const App* app);

// Adjust Last Operation: the panel shows while the operation is the last undo step; app_merge_redo runs it again with
// the settings in MergeUi (undo first).
bool app_merge_redo_available(App* app);
void app_merge_redo(App* app);
