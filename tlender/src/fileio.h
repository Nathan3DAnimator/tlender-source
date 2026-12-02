// .tlend scene files (UTF-8 text): view, meshes (vertices + polygons) and objects.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "scene.h"
#include "view3d.h"

bool scene_save_file(const Scene* s, const View3D* v, const char* path, char* err, size_t err_cap);
// The Rivora Engine export (tlend_engine.h): scene_save_file plus the evaluated meshes and the bake lines of x.
struct TlendEngineExtras;
bool scene_save_file_engine(const Scene* s, const View3D* v, const char* path, const struct TlendEngineExtras* x, char* err,
                            size_t err_cap);
// Loads into an empty scene (out is overwritten). The view is updated when v is not NULL.
bool scene_load_file(Scene* out, View3D* v, const char* path, char* err, size_t err_cap);
