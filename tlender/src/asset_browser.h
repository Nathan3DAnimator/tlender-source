// The Asset Browser (asset_browser.c): the libraries of app_assets.h shown like Unreal's Content Browser (sources tree,
// filters, chips, search, a grid or list with thumbnails, breadcrumb, favorites and collections) or like Substance
// Painter's shelf (categories on the left, a compact grid, the type filter and the search). The ED_ASSETS editor picks
// the style per area; other editors (the texturing workspace) draw it as a component with asset_browser_draw_ex.
//
// Dragging an asset carries the ASSET_DRAG_PAYLOAD payload (its AssetId) and lands on the 3D viewport, the Shader
// Editor, material slots and Outliner rows (asset_browser_drop_target after an item takes it).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "app.h"
#include "asset.h"

#define ASSET_DRAG_PAYLOAD "TL_ASSET"

typedef enum AssetBrowserStyle { ASSET_STYLE_CONTENT = 0, ASSET_STYLE_SHELF, ASSET_STYLE_COUNT } AssetBrowserStyle;

typedef struct AssetBrowserOpts {
    int style;                     // AssetBrowserStyle
    const char* const* categories; // the Shelf's categories (ids), in order; NULL: every category with a type
    int category_count;
    uint64_t type_mask;            // only these types (bit per type index); 0: all
    // A double click / Enter on an entry, handled by the caller (the texturing module applies its own types): true when
    // it took it (else the app applies it as usual).
    bool (*on_activate)(App* app, int entry, void* user);
    void* user;
    bool hide_header;              // no editor header row (inside another editor)
} AssetBrowserOpts;

// The ED_ASSETS editor in an area / floating window (its header switches the style).
void asset_browser_draw(App* app, float x, float y, float w, float h);
// The browser as a component at the current cursor of the current window, w x h. `id` keeps its state (folder,
// search, selection, zoom) between frames ("texturing_shelf").
void asset_browser_draw_ex(App* app, const char* id, float w, float h, const AssetBrowserOpts* o);
// Once per frame after the editors (ui_draw): a drag released over the 3D viewport or the Shader Editor applies the
// asset there; Ctrl+Shift+Space opens the content drawer.
void asset_browser_frame(App* app);
// After an ImGui item: when an asset was dropped on it, true with its entry index (the caller applies it).
bool asset_browser_drop_target(App* app, int* entry);
// The entry being dragged now (-1): editors can highlight what it would land on.
int asset_browser_dragging(App* app);
// Opens the content drawer (Unreal's Ctrl+Space): a floating Asset Browser along the bottom of the window.
void asset_browser_open_drawer(App* app);
