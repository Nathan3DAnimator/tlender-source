// Mesh interchange formats: Wavefront OBJ (+ MTL, io_obj.c), Stanford PLY (io_ply.c) and STL (io_stl.c) (io_formats.h has the contract).
#pragma once
#include "io_formats.h"

extern const IoFormat g_io_obj;
bool obj_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool obj_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);

extern const IoFormat g_io_ply;
bool ply_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool ply_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);

extern const IoFormat g_io_stl;
bool stl_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool stl_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);
