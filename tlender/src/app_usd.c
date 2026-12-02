// The app's side of the F4-4 block (USD, materials and caches): MaterialX files of the active material (P6, I35) and
// the panel row that calls them.
#include "app_usd.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "mtlx.h"
#include "platform.h"
#include "ui.h"

bool app_material_mtlx_export(App* app, const char* path, int model, char* msg, size_t cap) {
    Scene* s = &app->scene;
    const Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    int mi = o ? object_active_material(s, o) : -1;
    char err[256] = "";
    bool approx = false;
    bool ok = mi >= 0 && mtlx_export_material(s, mi, (MtlxModel)model, path, &approx, err, sizeof err);
    if (mi < 0) snprintf(err, sizeof err, "%s", TR("Nenhum material no slot ativo."));
    if (ok && approx) snprintf(msg, cap, TR("Material %s exportado em MaterialX (%s), aproximado: a árvore tem mais do que o modelo diz"),
                               s->materials[mi].name, TR(mtlx_model_name((MtlxModel)model)));
    else if (ok) snprintf(msg, cap, TR("Material %s exportado em MaterialX (%s)"), s->materials[mi].name, TR(mtlx_model_name((MtlxModel)model)));
    else snprintf(msg, cap, "%s", err);
    app_set_status(app, "%s", msg);
    return ok;
}

bool app_material_mtlx_import(App* app, const char* path, char* msg, size_t cap) {
    Scene* s = &app->scene;
    char err[256] = "";
    int first = -1;
    int n = mtlx_import_file(s, path, &first, err, sizeof err);
    if (n <= 0) {
        snprintf(msg, cap, "%s", err);
        app_set_status(app, "%s", msg);
        return false;
    }
    Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    if (o && o->type == OBJ_MESH && first >= 0) {
        if (o->slot_count == 0) object_set_material(o, first);
        else o->mat_slots[o->active_slot] = first;
    }
    undo_push(app, N_("Importar MaterialX"));
    snprintf(msg, cap, TR("%d material(is) importado(s) do MaterialX: %s"), n, s->materials[first].name);
    app_set_status(app, "%s", msg);
    return true;
}

void ui_material_mtlx_row(App* app) {
    static int model;
    float sc = ui_s();
    igSeparatorText("MaterialX");
    if (!mtlx_model_available((MtlxModel)model)) model = 0;
    igSetNextItemWidth(130 * sc);
    if (igBeginCombo("##mtlx_model", TR(mtlx_model_name((MtlxModel)model)), 0)) {
        for (int i = 0; i < MTLX_MODEL_COUNT; i++)
            if (mtlx_model_available((MtlxModel)i) && igSelectable_Bool(TR(mtlx_model_name((MtlxModel)i)), i == model, 0, V2(0, 0))) model = i;
        igEndCombo();
    }
    igSetItemTooltip(TR("O modelo de shading do MaterialX ao exportar"));
    igSameLine(0, 4 * sc);
    char msg[320];
    if (igButton(TR("Exportar .mtlx..."), V2(0, 0))) {
        const Scene* s = &app->scene;
        const Object* o = s->active >= 0 ? &s->objects[s->active] : NULL;
        int mi = o ? object_active_material(s, o) : -1;
        char path[1024];
        snprintf(path, sizeof path, "%s.mtlx", mi >= 0 ? s->materials[mi].name : "material");
        if (platform_file_dialog_ext(app->window, true, "MaterialX", "mtlx", path, sizeof path))
            app_material_mtlx_export(app, path, model, msg, sizeof msg);
    }
    igSetItemTooltip(TR("Grava o material do slot ativo como um documento MaterialX"));
    igSameLine(0, 4 * sc);
    if (igButton(TR("Importar .mtlx..."), V2(0, 0))) {
        char path[1024] = "";
        if (platform_file_dialog_ext(app->window, false, "MaterialX", "mtlx", path, sizeof path))
            app_material_mtlx_import(app, path, msg, sizeof msg);
    }
    igSetItemTooltip(TR("Lê os materiais de um documento MaterialX (Standard Surface ou OpenPBR) e põe o primeiro no slot ativo"));
}
