// The file formats of File > Import and File > Export, grouped like the menus: default formats (interchange formats
// any 3D program reads: FBX, glTF, USD, Alembic, OBJ, PLY, STL) and special formats (the native files of a specific
// program: Blender).
//
// Each interchange format describes itself in its own source file (an IoFormat named g_io_<format>: io_fbx.c,
// io_gltf.c...) with its import/export functions, the options its window shows and Blender's defaults; ui_io.c draws
// one generic import window and one export window from that. A new format: a header + source pair with its IoFormat,
// one IoFormatId, one line in FORMATS (io_formats.c) and the files in CMakeLists.txt. The .blend format has its own
// windows (blend_import.h / blend_export.h).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io_common.h"

typedef enum IoCategory { IO_CAT_DEFAULT = 0, IO_CAT_SPECIAL, IO_CAT_COUNT } IoCategory;

typedef enum IoFormatId {
    IO_FMT_BLEND = 0,
    IO_FMT_FBX,
    IO_FMT_GLTF,
    IO_FMT_USD,
    IO_FMT_ABC,
    IO_FMT_OBJ,
    IO_FMT_PLY,
    IO_FMT_STL,
    IO_FMT_VDB,
    IO_FMT_REALSCAN, // RealScan camera tracking (io_realscan.c)
    IO_FMT_RASSET,   // Rivora Engine (io_rasset.c), export only
    IO_FMT_AEJSX,    // I40: After Effects script with the camera and nulls (io_aejsx.c), export only
    IO_FMT_OTIO,     // I40: OpenTimelineIO, the sequencer's timeline (io_otio.c)
    IO_FMT_TLEND_ENGINE, // the .tlend for the Rivora Engine: evaluated meshes and baked nodes (tlend_engine.c), export only
    IO_FMT_COUNT
} IoFormatId;

// Reads `path` into s (through io_import_finish) / writes s to `path` (atomically where it can; s is left as it was).
// False with a translated message in err. rep may be NULL.
typedef bool (*IoImportFn)(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err,
                           size_t err_cap);
typedef bool (*IoExportFn)(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err,
                           size_t err_cap);

typedef struct IoFormat {
    IoFormatId id;
    IoCategory category;
    const char* name;        // menu label (msgid when translatable, else the format's own name: "FBX (.fbx)")
    const char* extensions;  // without dots, ';'-separated, the first one is the export default: "glb;gltf"
    const char* tooltip;     // msgid
    bool can_import, can_export;
    IoImportFn import_file;  // NULL for .blend (its own windows) and formats without an importer yet
    IoExportFn export_file;
    uint32_t import_opts, export_opts; // IoOptionBits the windows show
    const char* const* import_variants; // msgids of IoImportOptions.variant (NULL: none)
    int import_variant_count;
    const char* const* export_variants; // msgids of IoExportOptions.variant ("Binário", "ASCII"...)
    int export_variant_count;
    // Blender's defaults for this format (axes, scale, what is on), applied over io_*_options_default. May be NULL.
    void (*defaults)(IoImportOptions* imp, IoExportOptions* exp);
} IoFormat;

const IoFormat* io_format(IoFormatId id);
// Formats of a category in menu order: io_format_at(cat, i) for i < io_format_count(cat).
int io_format_count(IoCategory cat);
const IoFormat* io_format_at(IoCategory cat, int index);
const char* io_category_name(IoCategory cat, bool export_menu); // msgid
// The neutral defaults + the format's (either pointer may be NULL).
void io_format_defaults(const IoFormat* f, IoImportOptions* imp, IoExportOptions* exp);
// The format whose extensions include the file's (case-insensitive), NULL if none.
const IoFormat* io_format_for_path(const char* path);
