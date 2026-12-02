// Universal Scene Description (.usd, .usda, .usdc, .usdz) import and export (io_formats.h has the contract).
#pragma once
#include "io_formats.h"

extern const IoFormat g_io_usd;
bool usd_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap);
bool usd_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);
