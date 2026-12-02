// The Mesh Sequence Cache over USD files (plan item S41, usd_cache.c): a mesh or a point cloud imported from a USD
// prim whose points (or topology) are animated reads them from the file at each frame, as io_abc_cache.c does for
// Alembic; io_abc_cache.c sends the .usd/.usda/.usdc/.usdz paths here.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "scene.h"

bool usd_cache_is_usd(const char* path); // by the extension
bool usd_cache_evaluate(Scene* s, int object, Mesh* m);
bool usd_cache_status(const Scene* s, const Object* o, char* msg, size_t cap, int* samples, float* start, float* end);
int usd_cache_list_meshes(const char* path, void (*fn)(void* user, const char* name), void* user);
void usd_cache_close(const char* path); // NULL: every stage
