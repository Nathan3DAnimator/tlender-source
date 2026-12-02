// FBX (.fbx) import and export: Autodesk FBX 7.x, binary and ASCII (io_formats.h has the contract).
#pragma once
#include "io_formats.h"

extern const IoFormat g_io_fbx;
bool fbx_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool fbx_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);
