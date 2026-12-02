// OpenVDB in File > Import / Export (io_formats.h): importing adds a Volume object reading the file (a numbered file
// is a sequence when the next frames are there, like EmberGen's and Blender's caches); exporting writes the volume
// objects (smoke domains or files) as one VDB per frame in world space, or a flipbook: the frames side by side in one
// PNG atlas (EmberGen's flipbook export), drawn by an emission-absorption ray march seen from the front.
#pragma once
#include "io_formats.h"

extern const IoFormat g_io_vdb;

bool vdb_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool vdb_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);

// The flipbook of one volume object over frames [start, end] (step): `cols` x rows tiles of `tile` px (RGBA, straight
// alpha, 8 bits). Returns a malloc'ed image (*w, *h) or NULL. The scene is left at frame `restore`.
uint8_t* vdb_flipbook(Scene* s, int object, int start, int end, int step, int tile, int* cols, int* w, int* h);
