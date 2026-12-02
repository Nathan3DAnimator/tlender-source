// Universal Scene Description (.usd, .usda, .usdc, .usdz) import and export: the format's entry in File > Import /
// Export. The reading and composing of stages is in io_usd_data.c (layers, composition, usdz), io_usd_text.c (usda)
// and io_usd_crate.c (usdc); the conversions in io_usd_import.c and io_usd_export.c.
#include "io_usd.h"

#include "i18n.h"

static const char* const EXPORT_VARIANTS[3] = { N_("Binário (.usdc)"), N_("Texto (.usda)"), N_("Pacote (.usdz)") };

// Blender's defaults: the stage's axes and units on import (with its unit conversion); Z up, meters, copied
// textures and no animation on export.
static void usd_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    imp->use_file_axes = true;
    imp->forward = IO_AXIS_NEG_Z;
    imp->up = IO_AXIS_Y;
    exp->forward = IO_AXIS_Y;
    exp->up = IO_AXIS_Z;
    exp->animation = false;
    exp->bake = true;
    exp->path_mode = IO_PATH_COPY;
    exp->variant = 0;
}

const IoFormat g_io_usd = {
    IO_FMT_USD, IO_CAT_DEFAULT, "Universal Scene Description (.usd*)", "usdc;usda;usd;usdz",
    N_("Pixar USD: texto (.usda), binário (.usdc) e pacote com as texturas (.usdz)"),
    true, true,
    usd_import_file, usd_export_file,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_FILE_AXES | IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_ARMATURES | IO_OPT_CAMERAS | IO_OPT_LIGHTS | IO_OPT_NORMALS,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_ARMATURES | IO_OPT_APPLY_DEFORM | IO_OPT_CAMERAS | IO_OPT_LIGHTS | IO_OPT_FRAME_RANGE | IO_OPT_PATH_MODE | IO_OPT_VARIANT | IO_OPT_NORMALS | IO_OPT_UVS | IO_OPT_USD_LAYER | IO_OPT_MATERIALX,
    NULL, 0, EXPORT_VARIANTS, 3, usd_defaults,
};
