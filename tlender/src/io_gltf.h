// glTF 2.0 (.glb, .gltf + .bin) import and export (io_formats.h has the contract).
#pragma once
#include "io_formats.h"

extern const IoFormat g_io_gltf;
bool gltf_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool gltf_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);
