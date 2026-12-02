#include "io_formats.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

#include "i18n.h"
#include "io_abc.h"
#include "io_fbx.h"
#include "io_gltf.h"
#include "io_obj.h"
#include "io_rasset.h"
#include "tlend_engine.h"
#include "io_aejsx.h"
#include "io_otio.h"
#include "io_realscan.h"
#include "io_usd.h"
#include "io_vdb.h"

static const IoFormat BLEND = {
    IO_FMT_BLEND, IO_CAT_SPECIAL, "Blender (.blend)", "blend",
    N_("Arquivo nativo do Blender, convertido de/para a versão do Blender que você escolher"), true, true,
};

// Indexed by IoFormatId; the menu order inside each category is this order.
static const IoFormat* const FORMATS[IO_FMT_COUNT] = {
    [IO_FMT_BLEND] = &BLEND, [IO_FMT_FBX] = &g_io_fbx, [IO_FMT_GLTF] = &g_io_gltf, [IO_FMT_USD] = &g_io_usd,
    [IO_FMT_ABC] = &g_io_abc, [IO_FMT_OBJ] = &g_io_obj, [IO_FMT_PLY] = &g_io_ply,  [IO_FMT_STL] = &g_io_stl, [IO_FMT_VDB] = &g_io_vdb,
    [IO_FMT_REALSCAN] = &g_io_realscan, [IO_FMT_RASSET] = &g_io_rasset, [IO_FMT_AEJSX] = &g_io_aejsx, [IO_FMT_OTIO] = &g_io_otio,
    [IO_FMT_TLEND_ENGINE] = &g_io_tlend_engine,
};

const IoFormat* io_format(IoFormatId id) { return id >= 0 && id < IO_FMT_COUNT ? FORMATS[id] : NULL; }

int io_format_count(IoCategory cat) {
    int n = 0;
    for (int i = 0; i < IO_FMT_COUNT; i++) n += FORMATS[i]->category == cat;
    return n;
}

const IoFormat* io_format_at(IoCategory cat, int index) {
    for (int i = 0; i < IO_FMT_COUNT; i++)
        if (FORMATS[i]->category == cat && index-- == 0) return FORMATS[i];
    return NULL;
}

const char* io_category_name(IoCategory cat, bool export_menu) {
    if (cat == IO_CAT_DEFAULT) return export_menu ? N_("Exportadores padrão") : N_("Importadores padrão");
    return export_menu ? N_("Exportadores especiais") : N_("Importadores especiais");
}

void io_format_defaults(const IoFormat* f, IoImportOptions* imp, IoExportOptions* exp) {
    if (imp) io_import_options_default(imp);
    if (exp) io_export_options_default(exp);
    if (f && f->defaults) {
        IoImportOptions ti;
        IoExportOptions te;
        io_import_options_default(&ti);
        io_export_options_default(&te);
        f->defaults(imp ? imp : &ti, exp ? exp : &te);
    }
}

const IoFormat* io_format_for_path(const char* path) {
    const char* dot = path ? strrchr(path, '.') : NULL;
    if (!dot || strchr(dot, '/') || strchr(dot, '\\')) return NULL;
    dot++;
    size_t n = strlen(dot);
    for (int i = 0; i < IO_FMT_COUNT; i++) {
        const char* e = FORMATS[i]->extensions;
        while (e && *e) {
            const char* end = strchr(e, ';');
            size_t len = end ? (size_t)(end - e) : strlen(e);
            if (len == n) {
                size_t k = 0;
                while (k < n && tolower((unsigned char)e[k]) == tolower((unsigned char)dot[k])) k++;
                if (k == n) return FORMATS[i];
            }
            e = end ? end + 1 : NULL;
        }
    }
    return NULL;
}
