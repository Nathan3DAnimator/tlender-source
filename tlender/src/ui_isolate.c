// The Show / Hide submenus of the Object, Mesh, Curve and Armature menus and the View menu's Local View (app_isolate.c).
#include "ui.h"

void ui_show_hide_menu(App* app) {
    if (!ui_begin_menu(ICON_EYE_OPEN, TR("Mostrar/Ocultar"), true)) return;
    if (app->mode == MODE_EDIT) {
        if (ui_menu_item(ICON_NONE, TR("Ocultar selecionados"), KM_EDIT_HIDE, false, true)) app_edit_hide(app, false);
        if (ui_menu_item(ICON_NONE, TR("Ocultar não selecionados"), KM_EDIT_HIDE_UNSELECTED, false, true)) app_edit_hide(app, true);
        if (ui_menu_item(ICON_NONE, TR("Reexibir ocultos"), KM_EDIT_REVEAL, false, true)) app_edit_reveal(app);
    } else {
        Scene* s = &app->scene;
        bool any = scene_selected_count(s) > 0;
        if (ui_menu_item(ICON_NONE, TR("Ocultar selecionados"), KM_HIDE, false, any)) {
            for (int i = 0; i < s->object_count; i++)
                if (s->objects[i].selected) {
                    s->objects[i].hide = true;
                    s->objects[i].selected = false;
                }
            undo_push(app, N_("Ocultar"));
        }
        if (ui_menu_item(ICON_NONE, TR("Ocultar não selecionados"), KM_HIDE_UNSELECTED, false, any)) app_hide_unselected_objects(app);
        if (ui_menu_item(ICON_NONE, TR("Reexibir ocultos"), KM_UNHIDE, false, true)) {
            for (int i = 0; i < s->object_count; i++)
                if (s->objects[i].hide) {
                    s->objects[i].hide = false;
                    s->objects[i].selected = true;
                }
            undo_push(app, N_("Reexibir"));
        }
    }
    ui_end_menu();
}

void ui_local_view_menu_item(App* app) {
    if (ui_menu_item(ICON_VIEW_SELECTED, TR("Vista local"), KM_LOCAL_VIEW, app->view.local_bit != 0, true)) app_local_view_toggle(app);
}
