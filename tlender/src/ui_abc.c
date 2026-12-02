// The Mesh Sequence Cache modifier in the Modifiers tab (Blender's panel): file, Alembic object, on/off, vertex
// interpolation and what the file holds; the button that adds it.
#include <stdio.h>
#include <string.h>

#include "io_abc.h"
#include "platform.h"
#include "ui.h"

static void row_label(const char* text) {
    igAlignTextToFramePadding();
    igTextUnformatted(text, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

typedef struct ObjList {
    App* app;
    Object* o;
    bool changed;
} ObjList;

static void list_item(void* user, const char* name) {
    ObjList* l = user;
    if (igSelectable_Bool(name, strcmp(name, l->o->cache_object) == 0, 0, V2(0, 0)) && strcmp(name, l->o->cache_object) != 0) {
        snprintf(l->o->cache_object, sizeof l->o->cache_object, "%s", name);
        l->changed = true;
    }
}

static void first_mesh(void* user, const char* name) {
    Object* o = user;
    if (!o->cache_object[0]) snprintf(o->cache_object, sizeof o->cache_object, "%s", name);
}

void ui_mesh_cache_panel(App* app, Object* o) {
    Scene* s = &app->scene;
    if (!o->cache_modifier) return; // added from the Add Modifier menu (ui.c)
    bool on = o->cache_on;
    if (ui_panel_begin("mod_cache", o->cache_name[0] ? o->cache_name : "MeshSequenceCache", true, &on)) {
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "%s", o->cache_name);
        row_label(TR("Nome"));
        if (igInputText("##cachename", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0] &&
            strcmp(name, o->cache_name) != 0) {
            snprintf(o->cache_name, sizeof o->cache_name, "%s", name);
            undo_push(app, N_("Renomear modificador"));
        }
        // The file: typed (Enter) or chosen; a new file picks its first mesh when none is set
        char path[TL_CACHE_PATH_LEN];
        snprintf(path, sizeof path, "%s", o->cache_path);
        row_label(TR("Arquivo"));
        float bw = igCalcTextSize(TR("Procurar"), NULL, false, -1).x + igGetStyle()->FramePadding.x * 4;
        igSetNextItemWidth(-bw);
        bool set = igInputText("##cachepath", path, sizeof path, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
        igSameLine(0, -1);
        if (igButton(TR("Procurar"), V2(-1, 0)) &&
            platform_file_dialog_ext(app->window, false, "Alembic / USD", "abc;usd;usda;usdc;usdz", path, sizeof path)) // S41: USD too
            set = true;
        if (set && strcmp(path, o->cache_path) != 0) {
            snprintf(o->cache_path, sizeof o->cache_path, "%s", path);
            abc_cache_close(path); // read it anew
            abc_cache_list_meshes(path, first_mesh, o);
            app_evaluate(app);
            undo_push(app, N_("Arquivo do cache"));
        }
        row_label(TR("Objeto"));
        if (igBeginCombo("##cacheobj", o->cache_object[0] ? o->cache_object : TR("(nenhum)"), 0)) {
            ObjList l = { app, o, false };
            if (!abc_cache_list_meshes(o->cache_path, list_item, &l)) igTextDisabled(TR("Nenhuma malha no arquivo."));
            igEndCombo();
            if (l.changed) {
                app_evaluate(app);
                undo_push(app, N_("Objeto do cache"));
            }
        }
        if (igCheckbox(TR("Interpolar vértices"), &o->cache_interpolate)) {
            app_evaluate(app);
            undo_push(app, N_("Interpolar vértices"));
        }
        char msg[256];
        int samples = 0;
        float f0 = 0, f1 = 0;
        if (abc_cache_status(s, o, msg, sizeof msg, &samples, &f0, &f1))
            igTextDisabled(TR("%d amostra(s) de vértices, quadros %g a %g."), samples, f0, f1);
        else
            igTextColored(V4(1.0f, 0.45f, 0.4f, 1.0f), "%s", msg);
        if (o->deform_modifier) igTextDisabled(TR("O modificador Armature espera enquanto o cache está ligado."));
        if (ui_button(TR("Remover modificador"), ICON_TRASH, -1.0f)) {
            o->cache_modifier = false;
            app_evaluate(app);
            undo_push(app, N_("Remover modificador"));
        }
    }
    ui_panel_end();
    if (on != o->cache_on) {
        o->cache_on = on;
        app_evaluate(app);
        undo_push(app, on ? N_("Ligar modificador") : N_("Desligar modificador"));
    }
}
