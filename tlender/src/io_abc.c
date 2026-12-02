// Alembic (.abc) import and export: Ogawa archives, transforms, meshes and their animation (caches). The format
// description; the work is in io_abc_import.c, io_abc_cache.c, io_abc_export.c and io_abc_ogawa.c.
#include "io_abc.h"

#include "i18n.h"

static void abc_defaults(IoImportOptions* imp, IoExportOptions* exp) {
    if (imp) {
        imp->forward = IO_AXIS_NEG_Z; // Alembic is Y up
        imp->up = IO_AXIS_Y;
        imp->lights = false;          // the format has no lights Blender reads
        imp->armatures = false;
        imp->merge_vertices = false;
    }
    if (exp) {
        exp->forward = IO_AXIS_NEG_Z;
        exp->up = IO_AXIS_Y;
        exp->apply_deform = true;     // armature-deformed meshes become vertex caches, as in Blender
        exp->armatures = true;        // armature objects become transforms (no bones), as in Blender
        exp->lights = true;           // written as transforms, like Blender's exporter
    }
}

const IoFormat g_io_abc = {
    IO_FMT_ABC, IO_CAT_DEFAULT, "Alembic (.abc)", "abc",
    N_("Caches de animação: hierarquias, malhas com vértices animados e câmeras (arquivos Ogawa)"),
    true, true, // can_import, can_export
    abc_import_file, abc_export_file,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_CAMERAS | IO_OPT_NORMALS,
    IO_OPT_SCALE | IO_OPT_AXES | IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_MATERIALS | IO_OPT_ANIMATION |
        IO_OPT_APPLY_DEFORM | IO_OPT_CAMERAS | IO_OPT_NORMALS | IO_OPT_UVS | IO_OPT_TRIANGULATE | IO_OPT_FRAME_RANGE,
    NULL, 0, NULL, 0, abc_defaults,
};
