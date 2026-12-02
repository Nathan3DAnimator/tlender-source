#include "app_collections.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

void app_coll_move_selected(App* app, int c, bool link) {
    Scene* s = &app->scene;
    if (c < 0 || c >= s->colls.count) return;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        if (link) scene_coll_link(s, c, i);
        else scene_coll_move_object(s, i, c);
        n++;
    }
    if (!n) {
        app_set_status(app, "%s", TR("Nenhum objeto selecionado"));
        return;
    }
    scene_colls_update(s);
    app_set_status(app, link ? TR("%d objeto(s) ligado(s) a %s") : TR("%d objeto(s) movido(s) para %s"), n, scene_coll_name(s, c));
    undo_push(app, link ? N_("Ligar à coleção") : N_("Mover para coleção"));
}

int app_coll_new_with_selected(App* app, int parent, const char* name, bool move) {
    Scene* s = &app->scene;
    int c = scene_coll_new(s, parent, name && name[0] ? name : "Collection");
    if (c < 0) return -1;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        if (move) scene_coll_move_object(s, i, c);
        else scene_coll_link(s, c, i);
        n++;
    }
    scene_colls_update(s);
    app_set_status(app, TR("Coleção %s criada com %d objeto(s)"), scene_coll_name(s, c), n);
    undo_push(app, move ? N_("Mover para coleção") : N_("Criar nova coleção"));
    return c;
}

int app_coll_new(App* app, int parent) {
    Scene* s = &app->scene;
    int c = scene_coll_new(s, parent, "Collection");
    if (c < 0) return -1;
    s->colls.active = c;
    undo_push(app, N_("Nova coleção"));
    return c;
}

void app_coll_delete(App* app, int c, bool hierarchy) {
    Scene* s = &app->scene;
    if (c <= 0 || c >= s->colls.count) return;
    if (hierarchy) {
        // the collection and its children, from the highest index down (removing one doesn't move the lower ones)
        int n = s->colls.count;
        int* list = malloc(sizeof *list * (size_t)n);
        if (!list) return;
        int k = 0;
        for (int i = n - 1; i >= 1; i--)
            if (scene_coll_is_ancestor(s, c, i)) list[k++] = i;
        if (scene_coll_select_hierarchy_objects(s, c)) app_delete_selected_objects(app);
        for (int a = 0; a < k; a++) scene_coll_remove(s, list[a]);
        free(list);
    } else {
        scene_coll_remove(s, c);
    }
    undo_push(app, hierarchy ? N_("Excluir hierarquia") : N_("Excluir coleção"));
}

void app_coll_select_objects(App* app, int c, bool deselect) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) return;
    int n = scene_coll_objects(s, c, true, NULL, 0);
    int* objs = n ? malloc(sizeof *objs * (size_t)n) : NULL;
    if (n && !objs) return;
    scene_coll_objects(s, c, true, objs, n);
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[objs[i]];
        if (deselect) o->selected = false;
        else if (o->visible && !o->coll_hide_select) {
            o->selected = true;
            s->active = objs[i];
        }
    }
    free(objs);
    undo_push(app, deselect ? N_("Desmarcar objetos") : N_("Selecionar objetos"));
}

int app_coll_add_instance(App* app, int c) {
    Scene* s = &app->scene;
    if (c <= 0 || c >= s->colls.count) return -1;
    Object* o = scene_new_object(s, OBJ_EMPTY, scene_coll_name(s, c), s->cursor);
    if (!o) return -1;
    o->instance_type = OBJ_INSTANCE_COLLECTION;
    o->instance_collection = c;
    int index = s->object_count - 1;
    // the instance doesn't go into the collection it shows (Blender: into the active one, never itself)
    if (scene_coll_is_ancestor(s, c, s->colls.active)) scene_coll_move_object(s, index, s->colls.items[c].parent);
    scene_select_only(s, index);
    scene_colls_update(s);
    undo_push(app, N_("Instância de coleção"));
    return index;
}

void app_coll_flags_changed(App* app, const char* label) {
    Scene* s = &app->scene;
    s->colls.revision++;
    scene_colls_update(s);
    for (int i = 0; i < s->object_count; i++) // what can't be seen or picked can't stay selected
        if (!s->objects[i].visible || s->objects[i].coll_hide_select)
            if (!(app->mode != MODE_OBJECT && i == app->edit_object)) s->objects[i].selected = false;
    undo_push(app, label);
}

CollUi* app_coll_ui(App* app) {
    if (!app->coll_ui) {
        app->coll_ui = calloc(1, sizeof *app->coll_ui);
        if (app->coll_ui) snprintf(app->coll_ui->new_name, sizeof app->coll_ui->new_name, "Collection");
    }
    return app->coll_ui;
}

void app_coll_open_menu(App* app, bool link) {
    CollUi* cu = app_coll_ui(app);
    if (!cu || app->mode != MODE_OBJECT) return;
    if (scene_selected_count(&app->scene) == 0) {
        app_set_status(app, "%s", TR("Nenhum objeto selecionado"));
        return;
    }
    cu->open_menu = true;
    cu->link = link;
}

int app_coll_duplicate(App* app, int c, bool linked) {
    Scene* s = &app->scene;
    if (c <= 0 || c >= s->colls.count) return -1;
    if (!linked && app->mode != MODE_OBJECT) return -1; // the objects are duplicated in Object Mode only
    int nc = scene_coll_duplicate_linked(s, c);
    if (nc < 0) return -1;
    if (!linked) {
        // Blender's Duplicate Collection: the objects too. The copies join their originals' collections, so they keep
        // only the new tree's, and the originals leave it.
        int n = scene_coll_objects(s, nc, true, NULL, 0);
        int* objs = n ? malloc(sizeof *objs * (size_t)n) : NULL;
        if (objs) {
            scene_coll_objects(s, nc, true, objs, n);
            for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
            for (int k = 0; k < n; k++) s->objects[objs[k]].selected = true;
            int before = s->object_count;
            scene_duplicate_selected(s);
            for (int i = 0; i < s->colls.link_count;) {
                CollLink l = s->colls.links[i];
                bool in_new = scene_coll_is_ancestor(s, nc, l.collection);
                bool drop = (l.object >= before && !in_new) || (l.object < before && in_new);
                if (drop) scene_coll_unlink(s, l.collection, l.object); // shifts the list: look at i again
                else i++;
            }
            scene_colls_update(s);
            free(objs);
        }
    }
    scene_coll_select_all(s, false);
    s->colls.items[nc].selected = true;
    s->colls.active = nc;
    undo_push(app, linked ? N_("Duplicar coleção ligada") : N_("Duplicar coleção"));
    return nc;
}

void app_outliner_delete(App* app) {
    Scene* s = &app->scene;
    int nsel = scene_coll_selected_count(s);
    bool objs = scene_selected_count(s) > 0;
    // the selected collections (from the highest index down: removing one doesn't move the lower ones); their
    // objects go to the parents, as Blender's Outliner Delete
    for (int k = s->colls.count - 1; k >= 1 && nsel; k--)
        if (s->colls.items[k].selected) scene_coll_remove(s, k);
    scene_colls_update(s);
    if (objs && app->mode == MODE_OBJECT) app_delete_selected_objects(app); // one undo step with the collections
    else if (nsel) undo_push(app, N_("Excluir coleção"));
}
