// Texture Paint mode in the app (app_texpaint.c): the painted mesh's project (made on the first entry), the tools
// with a brush preset each, the strokes from the mouse or a pen in the 3D viewport and in the 2D view, the occlusion
// buffer of the view, the modals (F, Shift+F, moving the stencil), what the viewport shows (material, a channel, a
// mask), the operations of the Layers / Properties / Shelf editors (each one an undo step), the bake and the export.
// The core is texpaint.h / texbrush.h / texcomp.h; the UI is ui_texpaint.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "texbrush.h"
#include "texdrop.h"
#include "texexport.h"
#include "texgpu.h"
#include "texlib.h"

struct App;

typedef enum TexPaintPhase {
    TPP_NONE = 0, TPP_STROKE, TPP_SIZE, TPP_FLOW, TPP_STENCIL
} TexPaintPhase;

typedef struct TexPaintApp {
    int tool;                       // TexTool
    TexBrush brush[TT_COUNT];       // a preset per tool, like Substance's tool properties
    char brush_asset[TT_COUNT][96]; // the shelf brush each one came from ("" none)
    int phase;                      // TexPaintPhase
    bool view2d;                    // the stroke runs in the 2D view
    TexStroke stroke;
    bool stroke_on;
    TexDepth depth;                 // the view's occlusion buffer (rebuilt when the view or the mesh changes)
    uint64_t depth_key;
    TexGpuView gpu;                 // what the painted object shows (EditOverlay.texpaint)
    int display, channel;           // TexDisplayMode, the channel of TDM_CHANNEL
    bool line_ok;                   // Shift+click draws a line from the last stroke's end
    float line_x, line_y;
    bool line_2d;
    float modal_x, modal_start;     // F / Shift+F, the stencil
    float stencil_px, stencil_py;
    bool clone_set;                 // Ctrl+click set the clone source (view pixels)
    float clone_x, clone_y;
    bool hover;                     // the mouse over a painting view (the cursor)
    float hover_x, hover_y;         // screen pixels
    int hover_frame;                // the ImGui frame the hover was set (stale when the UI took the mouse)
    double dab_ms, stroke_ms, last_edit;
    int stroke_dabs, stroke_blocks;
    // the 2D view (ui_texpaint.c): pan / zoom of the UV square and the tile under the mouse
    float v2_x, v2_y, v2_zoom;      // UV point at the view's center, pixels per UV unit (0: fit on first draw)
    // the shelf
    int shelf_type;                 // TexAssetType, -1 all
    char shelf_search[64];
    char shelf_category[48];
    int shelf_drag;                 // an asset being dragged (-1)
    // dialogs (ui_texpaint.c draws them)
    bool show_export, show_new, show_bake, show_save;
    int save_kind;                  // 0 smart material, 1 smart mask, 2 material (fill), 3 brush
    char save_name[64];
    int export_preset;
    TexExportOptions export_opt;
    char export_dir[1024];
    char report[256];
    int new_template, new_res;      // the New project dialog (textemplate index, texels)
    bool new_udim;
    int bake_mask;                  // MeshMapType bits
    int bake_res;
    int bake_high;                  // a high poly object (-1: the mesh itself)
    int bake_aa;                    // antialiasing samples per pixel side (1, 2, 4)
    int bake_ao_rays;
    bool bake_active_only;          // only the active texture set (else all of them)
    double bake_seconds;            // the last bake (0: none this session)
    uint32_t bake_hint_closed;      // a set whose "not baked" notice was closed (its uid)
    int bake_id_source;             // the ID map's colors: -1 automatic, else MeshMapSettings.id_source
    float bake_frontal, bake_rear;  // the high poly's ray distances (relative to the bounding box)
    // I34: the paintable cage (a vertex group of the low poly painted in Weight Paint: MeshMapSettings.cage_group) and
    // Auto Rebake (the maps baked again a moment after the low or the high poly, their UVs or the cage change)
    char bake_cage_group[64];
    float bake_cage_reach;
    bool auto_rebake;
    uint64_t rebake_key;            // the last key seen
    double rebake_seen, rebake_check; // when it changed (0: settled); the last time it was computed
    int rebakes;                    // how many Auto Rebake started (the status, the tests)
    // I34: Transfer to another UV map (the dialog)
    bool show_transfer;
    int transfer_uv;                // index into textransfer_uv_maps (1..)
    // dragging an asset over the painted mesh (texdrop.h): the region under the mouse, highlighted, takes it
    int drop_mode;                  // TexDropMode (the header's "Soltar em")
    TexDropTarget drop;             // the target under the mouse while dragging (valid: highlighted)
    int drop_frame;                 // the ImGui frame drop was set (stale afterwards)
    TexDropCache drop_cache;
    bool auto_bake;                 // smart materials, masks and generators bake the missing mesh maps (Substance asks)
    // the eyedropper of a Color Selection effect: the next click on the mesh picks the ID color into it
    uint32_t pick_id_effect;        // the effect's uid, 0: off
    bool pick_id_add;               // add the color (else replace the colors)
} TexPaintApp;

TexPaintApp* app_texpaint(struct App* app); // created on first use (NULL without memory)
TexProject* app_texpaint_project(struct App* app); // the painted object's, NULL outside the mode or without one
TexSet* app_texpaint_set(struct App* app);         // its active texture set
TexLayer* app_texpaint_layer(struct App* app);     // the active layer, NULL
void app_texpaint_enter(struct App* app);
void app_texpaint_exit(struct App* app);
void app_texpaint_after_undo(struct App* app);     // a stroke ends, the occlusion buffer is made again
const TexGpuView* app_texpaint_gpu_view(struct App* app); // NULL outside the mode
// Every frame: the texset images catch up with the painting when something else needs them (an idle moment).
void app_texpaint_tick(struct App* app);

// Input (input.c for the 3D viewport, ui_texpaint.c for the 2D view). x, y: screen pixels.
bool app_texpaint_busy(struct App* app);         // a stroke or a modal owns the mouse
void app_texpaint_press(struct App* app, float x, float y);
void app_texpaint_update(struct App* app, float x, float y); // every frame while busy
void app_texpaint_hover(struct App* app, float x, float y, bool over);
void app_texpaint_keys(struct App* app, float x, float y);   // KMC_TEXPAINT
// The 2D view: UV (0, 0) at (ox, oy) on the screen, scale pixels per UV unit (v grows up).
void app_texpaint_press_2d(struct App* app, float x, float y, float ox, float oy, float scale);
void app_texpaint_update_2d(struct App* app, float x, float y, float ox, float oy, float scale);
TexBrush* app_texpaint_brush(struct App* app);  // the active tool's
void app_texpaint_set_tool(struct App* app, int tool);

// Operations (Layers, Properties, Shelf, menus): one undo step each
void app_texpaint_changed(struct App* app, const char* label_msgid); // a property edit done: touch the set, undo step
int app_texpaint_add_layer(struct App* app, int type);  // TexLayerType above the active layer; the new index
void app_texpaint_delete_layer(struct App* app);
void app_texpaint_duplicate_layer(struct App* app);
void app_texpaint_group_layers(struct App* app);        // the active layer into a new folder
void app_texpaint_move_layer(struct App* app, int index, int target, int depth);
void app_texpaint_select_layer(struct App* app, int index, bool mask, int effect);
void app_texpaint_add_mask(struct App* app, int bg);    // 0 black, 1 white
void app_texpaint_remove_mask(struct App* app);
void app_texpaint_add_effect(struct App* app, bool mask, int type, const char* gen_id);
void app_texpaint_remove_effect(struct App* app, bool mask, int index);
void app_texpaint_add_instance(struct App* app);        // an instance of the active layer
// A shelf asset on the active set: materials make a fill layer, smart materials a folder, smart masks go on the
// active layer, alphas and brushes into the brush, generators / filters as effects of the active layer's mask.
bool app_texpaint_apply_asset(struct App* app, int asset);
bool app_texpaint_apply_texasset(struct App* app, const TexAsset* a);
bool app_texpaint_apply_entry(struct App* app, int entry); // an entry of the asset database (the Shelf)
bool app_texpaint_save_asset(struct App* app, int kind, const char* name);
void app_texpaint_set_active_set(struct App* app, int index);
void app_texpaint_set_resolution(struct App* app, int res);
void app_texpaint_new_project(struct App* app, int template_index, int res, bool udim); // replaces the object's
void app_texpaint_bake(struct App* app);                // the mesh maps of every set (busy task)
// I34: the key of what a bake reads (the low poly's and the high poly's points, faces, UVs, matrices and the cage
// group): Auto Rebake bakes again when it differs from the maps'.
uint64_t app_texpaint_bake_key(struct App* app);
// I34: every painted texel of the project moved to the corner attribute `uv_name` (another UV map of the mesh), which
// becomes the mesh's UV map (textransfer_project); an undo step. False with the reason in the status line.
bool app_texpaint_transfer_uv(struct App* app, const char* uv_name);
// I34: the cage group (made when missing, the active vertex group) and Weight Paint to paint it.
void app_texpaint_paint_cage(struct App* app);
void app_texpaint_export(struct App* app);              // the export dialog's preset and options
void app_texpaint_cycle_channel(struct App* app, int dir);
// Dragging a texturing asset over the 3D viewport in the mode: the target under the mouse (highlighted next frame);
// false when the entry is no texturing asset or nothing of the mesh is under the mouse.
bool app_texpaint_drag_over(struct App* app, int entry, float x, float y);
// Dropping it there: the asset on the target's texture set (made active) and, for an ID / UV island / mesh part
// target, the new layer masked to the region. The mode stays. One undo step.
bool app_texpaint_drop_entry(struct App* app, int entry, float x, float y);
// The mesh maps that smart materials, smart masks and generators read baked for the active set if it has none
// (deferred: the busy task between frames). True when a bake was queued.
bool app_texpaint_ensure_maps(struct App* app);
// The Color Selection eyedropper: arm it for an effect of the active layer's mask (uid), or click (screen pixels).
void app_texpaint_pick_id_begin(struct App* app, uint32_t effect_uid, bool add);
bool app_texpaint_pick_id_click(struct App* app, float x, float y);
// Adds a mask with a Color Selection to the active layer (Substance's "Add mask with color selection") and arms the
// eyedropper.
void app_texpaint_add_color_select_mask(struct App* app);
// Imports a PBR material (texpbr.h) from texture files, a folder or a .zip into the asset browser's target library (or
// the user's) and, in the mode, puts it on the active texture set. False with the status line saying why.
bool app_texpaint_import_pbr(struct App* app, const char* const* paths, int count);
