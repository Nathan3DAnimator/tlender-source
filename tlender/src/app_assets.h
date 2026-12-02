// The app's asset libraries (asset.h): made from the preferences on first use (the project's "Assets" folder next to
// the open .tlend, the user library, the extra folders, the built-in one), thumbnails made in the background, applying
// a dropped or double-clicked asset with the app's context (view, cursor, undo), Mark as Asset and files dropped from
// Windows.
#pragma once
#include <stdbool.h>

#include "app.h"
#include "asset.h"

AssetDB* app_assets(App* app);          // the libraries (made on the first call)
void app_assets_reload(App* app);       // the libraries again from the preferences
void app_assets_tick(App* app);         // every frame: thumbnails, the project library, writing the packs
void app_assets_flush(App* app);        // writes the packs and the user state now (the thumbnails keep going)
void app_assets_shutdown(App* app);     // writes everything, stops the thumbnails

// Thumbnails: the browser asks for the entries it shows that have none (the newest requests run first).
void app_assets_thumb_request(App* app, AssetId id);
// 0 nothing asked, 1 waiting or running, 2 made since asked (load it), -1 failed or not possible (show the icon)
int app_assets_thumb_state(App* app, AssetId id);
void app_assets_thumb_forget(App* app, AssetId id); // made again (Recreate thumbnail)
int app_assets_thumbs_pending(App* app);

// Where Mark as Asset puts new assets: the library and folder the browser shows (when it can be written), else the
// user library's root.
void app_assets_set_target(App* app, int lib, const char* catalog);
int app_assets_target(App* app, const char** catalog);

// Applying: a double click / Enter (objects at the 3D cursor, materials on the active object), a drop at a screen point
// (the 3D viewport: on the object or the surface under it; the Shader Editor: a node there), a material slot. One undo
// step each; false with the message in the status bar.
bool app_asset_activate(App* app, int entry);
bool app_asset_drop(App* app, int entry, float mx, float my);
bool app_asset_drop_slot(App* app, int entry, int object, int slot);
// Files dropped from Windows (the window's drop callback): taken by the browser under the mouse (imported into its
// folder) or, over a 3D viewport, applied there.
void app_assets_os_drop(App* app, int count, const char** paths, float mx, float my);
int app_assets_os_drop_take(App* app, const char*** paths); // the pending ones (cleared by the next tick)
int app_assets_os_drop_peek(App* app, const char*** paths); // the pending ones, left there

// Mark as Asset (Blender) / Add to library (Unreal): into the target library and folder, its thumbnail made next.
void app_assets_mark_selected(App* app);
void app_assets_mark_material(App* app, int material);
void app_assets_mark_pose(App* app);           // the posed bones (the selected ones) of the armature in Pose Mode
void app_assets_mark_action(App* app, int action);
void app_assets_mark_image(App* app, int image); // an image of the scene's list
