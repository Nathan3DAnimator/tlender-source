// The app's side of the F4-4 block (USD, materials and caches; app_usd.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "app.h"

// The active object's active material to a .mtlx (model: MtlxModel) / the materials of a .mtlx into the scene, the
// first on the active slot (one undo step). msg gets what the status bar shows.
bool app_material_mtlx_export(App* app, const char* path, int model, char* msg, size_t cap);
bool app_material_mtlx_import(App* app, const char* path, char* msg, size_t cap);
// The MaterialX row of the Material properties: the model, Exportar .mtlx..., Importar .mtlx...
void ui_material_mtlx_row(App* app);
