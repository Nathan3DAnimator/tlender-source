// Alembic (.abc, Ogawa) import and export (io_formats.h has the contract), like Blender's: the importer turns IXform
// hierarchies into objects (an Xform with one geometry child becomes that object), animated transforms into F-curves,
// IPolyMesh / ISubD into meshes (face sets into material slots) and ICamera into cameras; meshes whose vertices or
// topology change get the Mesh Sequence Cache modifier, which reads the file again at every frame. The exporter writes
// one Xform per object (+ its mesh or camera), every frame of the range, the meshes deformed.
#pragma once
#include "io_formats.h"

extern const IoFormat g_io_abc;
bool abc_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool abc_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);

// --- Mesh Sequence Cache (Object.cache_*) -------------------------------------------------------------------------
// Puts the object's mesh at the scene's frame into the mesh's deformed copy (m->deform_on), reading the archive kept
// open and mapped (only the vertices when the topology stays; the whole mesh where it changes). Called by
// scene_evaluate for objects with the modifier on; false (file or object missing, bad data) leaves the mesh as stored.
bool abc_cache_evaluate(Scene* s, int object, Mesh* m);
// The modifier's state for the Properties panel: true when it reads, else a translated message in msg. With the
// archive open, *samples gets the mesh's vertex samples and *start/*end their frame range.
bool abc_cache_status(const Scene* s, const Object* o, char* msg, size_t cap, int* samples, float* start, float* end);
// Closes a cached archive (an export is about to overwrite the file, or the file changed): read again when needed.
// NULL closes all of them.
void abc_cache_close(const char* path);
// The Alembic objects of a file that hold meshes (for the panel's object list): calls fn for each full name.
int abc_cache_list_meshes(const char* path, void (*fn)(void* user, const char* name), void* user);
// Adds the modifier to a mesh object with Blender's defaults (on, interpolating, Alembic's Y-up axes).
void abc_cache_modifier_init(Object* o, const char* path, const char* object_path);
