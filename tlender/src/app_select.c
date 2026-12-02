// Object Mode's Select menu (the 3D view header, ui_view3d_menus.c): Select All by Type, Select Active Camera and
// Select Grouped, as Blender's object.select_by_type / select_camera / select_grouped.
#include "app.h"
#include "collection.h"
#include "render.h"

static int count_selected_objects(App* app) {
    int n = scene_selected_count(&app->scene);
    if (n > 0 && (app->scene.active < 0 || !app->scene.objects[app->scene.active].selected))
        for (int i = 0; i < app->scene.object_count; i++)
            if (app->scene.objects[i].selected) {
                app->scene.active = i;
                break;
            }
    return n;
}

int app_select_by_type(App* app, int type) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) return scene_selected_count(s);
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].visible && (int)s->objects[i].type == type) s->objects[i].selected = true;
    return count_selected_objects(app);
}

int app_select_active_camera(App* app) {
    Scene* s = &app->scene;
    int c = app->mode == MODE_OBJECT ? render_find_camera(s) : -1;
    if (c < 0 || c >= s->object_count) return -1;
    scene_select_only(s, c);
    return 1;
}

static bool object_in_coll(const Scene* s, int object, int c) {
    int colls[64];
    int n = scene_object_colls(s, object, colls, 64);
    if (n == 0) return c == 0; // the Scene Collection
    for (int k = 0; k < n && k < 64; k++)
        if (colls[k] == c) return true;
    return false;
}

int app_select_grouped(App* app, int which) {
    Scene* s = &app->scene;
    int a = s->active;
    if (app->mode != MODE_OBJECT || a < 0 || a >= s->object_count) return scene_selected_count(s);
    const Object* act = &s->objects[a];
    int acolls[64];
    int nacolls = which == SELGROUP_COLLECTION ? scene_object_colls(s, a, acolls, 64) : 0;
    if (which == SELGROUP_COLLECTION && nacolls == 0) acolls[nacolls++] = 0;
    int parent = act->parent >= 0 && act->parent < s->object_count ? act->parent : -1;
    if (which == SELGROUP_PARENT && parent < 0) return scene_selected_count(s);
    // Blender's select_grouped (extend off): the rest is deselected, the active object stays active
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->visible) continue;
        bool pick = false;
        switch (which) {
        case SELGROUP_CHILDREN: // anywhere under the active object
            for (int p = o->parent, d = 0; p >= 0 && p < s->object_count && d < 256 && !pick; p = s->objects[p].parent, d++)
                pick = p == a;
            break;
        case SELGROUP_CHILDREN_IMMEDIATE: pick = o->parent == a; break;
        case SELGROUP_PARENT: pick = i == parent; break;
        case SELGROUP_TYPE: pick = o->type == act->type; break;
        case SELGROUP_COLLECTION:
            for (int k = 0; k < nacolls && k < 64 && !pick; k++) pick = object_in_coll(s, i, acolls[k]);
            break;
        default: break;
        }
        if (pick) o->selected = true;
    }
    if (which == SELGROUP_PARENT) s->active = parent; // Blender makes the parent the active object
    return scene_selected_count(s);
}
