// TLENDER_SMOKE=animprop (tudo animável: animprop.h, ui_animprop.c) in the running program, through the fields' own
// hooks: a window draws the cube's Disable in Renders checkbox, its Display As dropdown, its material's Base Color and the
// light's Power on the scene's own values; the mouse goes over each (ImGui's event queue) and I keys it on frame 1, the
// values change and I keys them again on frame 11; the right-click menu opens over the checkbox; Ctrl+D over the Power
// adds a driver (its expression set to frame * 10). Then the curves are checked (constant keys on the checkbox and the
// dropdown), the values at frames 6 and 11, the Dope Sheet's channel rows, a floating Dope Sheet drawn for a few frames,
// and undo takes everything away. Ends "animprop: OK" or "animprop: FALHOU".
#include "anim_channels.h"
#include "animprop.h"

#define AP_SM_BC "material_slots[0].material.node_tree.nodes[\"Principled BSDF\"].inputs[\"Base Color\"].default_value"

static bool animprop_step(App* app, int step) {
    static int bad, base_pos, cube, light, flt, drv;
    static float cx[4], cy[4];
    static float* base_color;
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    if (step == 0) {
        bad = 0;
        flt = -1;
        drv = -1;
        base_color = NULL;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_set_frame(app, 1);
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        Object* o = &s->objects[cube];
        if (o->slot_count < 1 || o->mat_slots[0] < 0) {
            int mi = scene_add_material(s, "SmokeAnim");
            if (mi >= 0) object_set_material(&s->objects[cube], mi);
        }
        light = -1;
        for (int i = 0; i < s->object_count && light < 0; i++)
            if (s->objects[i].type == OBJ_LIGHT) light = i;
        if (light < 0) light = scene_add_light(s, v3(4, 1, 6));
        undo_push(app, "animprop: cubo");
        sm_log("animprop: cubo %d com material, luz %d", cube, light);
    }
    // The material's Base Color (its Principled BSDF's input), found again every frame (undo may move the tree)
    base_color = NULL;
    if (cube < s->object_count && s->objects[cube].slot_count > 0) {
        int mi = s->objects[cube].mat_slots[0];
        NodeTree* t = mi >= 0 && mi < s->material_count ? s->materials[mi].tree : NULL;
        int pn = t ? nodetree_surface_principled(t) : -1;
        const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
        for (int k = 0; pn >= 0 && d && k < d->nin; k++)
            if (strcmp(d->in[k].name, "Base Color") == 0) base_color = t->nodes[pn].in[k];
    }
    // The window with the four fields, every frame
    if (step < 60 && cube < s->object_count && light >= 0 && light < s->object_count) {
        Object* o = &s->objects[cube];
        Object* L = &s->objects[light];
        igSetNextWindowPos(V2(320.0f, 200.0f), ImGuiCond_Always, V2(0, 0));
        if (step < 27 || step > 33) igSetNextWindowFocus(); // focusing it would close the menu
        if (igBegin("smoke animprop", NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            static const char* disp[3] = { "Solid", "Wire", "Bounds" };
            igCheckbox("hide_render##ap", &o->hide_render);
            ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
            cx[0] = a.x + 8.0f, cy[0] = (a.y + b.y) * 0.5f;
            igSetNextItemWidth(160.0f);
            igDragFloat("energy##ap", &L->light_power_w, 1.0f, 0.0f, 0.0f, "%.1f", 0);
            a = igGetItemRectMin(), b = igGetItemRectMax();
            cx[3] = (a.x + b.x) * 0.5f, cy[3] = (a.y + b.y) * 0.5f;
            if (base_color) {
                igColorEdit4("base##ap", base_color, ImGuiColorEditFlags_NoInputs);
                a = igGetItemRectMin(), b = igGetItemRectMax();
                cx[2] = a.x + 6.0f, cy[2] = (a.y + b.y) * 0.5f;
            }
            igSetNextItemWidth(160.0f);
            // The dropdown: Display As is a byte drawn on an int copy, as the modifiers' enums (ui_ap_alias)
            int dt = o->display_type;
            ui_ap_alias(&dt, &o->display_type, 0);
            ui_ap_pre(&dt, 0);
            bool open = igBeginCombo("display##ap", disp[o->display_type % 3], 0);
            ui_ap_post(&dt, 0, 1, false);
            a = igGetItemRectMin(), b = igGetItemRectMax();
            cx[1] = a.x + 20.0f, cy[1] = (a.y + b.y) * 0.5f;
            if (open) {
                for (int i = 0; i < 3; i++)
                    if (igSelectable_Bool(disp[i], o->display_type == i, 0, V2(0, 0))) o->display_type = (uint8_t)i;
                igEndCombo();
            }
        }
        igEnd();
    }
    // The script: [step, field, what] (1: I, 2: Ctrl+D, 3: right click)
    static const int script[][3] = {
        { 3, 0, 1 }, { 7, 1, 1 }, { 11, 2, 1 },                  // frame 1: I on the checkbox, the dropdown, the color
        { 16, 0, 1 }, { 20, 1, 1 }, { 24, 2, 1 },                 // frame 11, values changed: I again
        { 29, 0, 3 },                                             // the menu over the checkbox
        { 35, 3, 2 },                                             // Ctrl+D over the Power
    };
    int field = -1;
    for (size_t k = 0; k < sizeof script / sizeof script[0]; k++)
        if (step >= script[k][0] - 2 && step <= script[k][0] + 1) field = script[k][1];
    if (field >= 0 && step >= 1) ImGuiIO_AddMousePosEvent(io, cx[field], cy[field]);
    for (size_t k = 0; k < sizeof script / sizeof script[0]; k++) {
        if (step != script[k][0]) continue;
        if (script[k][2] == 1) sm_key_tap(ImGuiKey_I);
        if (script[k][2] == 2) {
            ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, true);
            ImGuiIO_AddKeyEvent(io, ImGuiKey_D, true);
            ImGuiIO_AddKeyEvent(io, ImGuiKey_D, false);
        }
        if (script[k][2] == 3) {
            ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Right, true);
            ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Right, false);
        }
    }
    if (step == 38) ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, false);
    if (step == 14) { // frame 11: the values change (as an edit would)
        app_set_frame(app, 11);
        s->objects[cube].hide_render = true;
        s->objects[cube].display_type = DISPLAY_WIRE;
        if (base_color) base_color[0] = 1.0f, base_color[1] = 0.1f, base_color[2] = 0.05f;
        return true;
    }
    if (step == 31) { // the menu is open over the checkbox
        bool open = igGetCurrentContext()->OpenPopupStack.Size > 0;
        if (!open) bad++;
        sm_log("animprop: menu do botão direito aberto sobre a caixa%s", open ? "" : "  ERRADO");
        sm_key_tap(ImGuiKey_Escape);
        return true;
    }
    if (step == 41) {
        char lv[40];
        snprintf(lv, sizeof lv, "data.energy");
        drv = rig_driver_find(s, light, "", CH_PROP, lv);
        if (drv >= 0) {
            Driver* d = &s->rig.drivers[drv];
            d->type = DRIVER_EXPR;
            snprintf(d->expr, sizeof d->expr, "frame * 10");
            d->var_count = 0;
            // a Context Property variable (not in the expression): the driver editor draws its type by name for the next
            // frames; that name was missing and drew a NULL string (#177)
            int cv = rig_driver_var_add(s, drv, DVAR_CONTEXT);
            if (cv >= 0) snprintf(d->vars[cv].t[0].prop, sizeof d->vars[cv].t[0].prop, "render.resolution_x");
            if (cv < 0 || d->vars[cv].t[0].object != TL_OWNER_SCENE) bad++;
            rig_touch(s);
        }
        if (drv < 0) bad++;
        sm_log("animprop: Ctrl+D na potência fez o driver %d%s", drv, drv >= 0 ? "" : "  ERRADO");
        return true;
    }
    if (step < 44) return true;
    if (step == 44) {
        // The curves the I key made
        FCurve* hr = animprop_curve(s, cube, "hide_render", 0, false);
        FCurve* dt = animprop_curve(s, cube, "display_type", 0, false);
        FCurve* bc = animprop_curve(s, cube, AP_SM_BC "[0]", 0, false);
        bool ok = hr && hr->count == 2 && hr->keys[0].interp == INTERP_CONSTANT && dt && dt->count == 2 &&
                  dt->keys[0].interp == INTERP_CONSTANT && bc && bc->count == 2;
        if (!ok) bad++;
        sm_log("animprop: tecla I nos campos: caixa %d chaves, dropdown %d, cor %d (constantes na caixa e no dropdown)%s", hr ? hr->count : 0,
               dt ? dt->count : 0, bc ? bc->count : 0, ok ? "" : "  ERRADO");
        // The values along the timeline
        app_set_frame(app, 6);
        float mid = base_color ? base_color[0] : -1.0f;
        sm_log("animprop: chaves da cor: %.3f no %g, %.3f no %g; quadro 6: caixa %d, exibir %d, potência %.1f", bc && bc->count > 0 ? bc->keys[0].value : -1.0f,
               bc && bc->count > 0 ? bc->keys[0].frame : -1.0f, bc && bc->count > 1 ? bc->keys[1].value : -1.0f, bc && bc->count > 1 ? bc->keys[1].frame : -1.0f,
               s->objects[cube].hide_render, s->objects[cube].display_type, s->objects[light].light_power_w);
        bool at6 = !s->objects[cube].hide_render && s->objects[cube].display_type == DISPLAY_SOLID && mid > 0.3f && mid < 0.95f &&
                   fabsf(s->objects[light].light_power_w - 60.0f) < 1e-3f;
        app_set_frame(app, 11);
        bool at11 = s->objects[cube].hide_render && s->objects[cube].display_type == DISPLAY_WIRE && base_color &&
                    fabsf(base_color[0] - 1.0f) < 1e-4f && fabsf(s->objects[light].light_power_w - 110.0f) < 1e-3f;
        if (!at6 || !at11) bad++;
        sm_log("animprop: quadro 6 (caixa desligada, Sólido, vermelho %.3f, potência pelo driver) e 11 (ligada, Aramado, 1, 110 W)%s", mid,
               at6 && at11 ? "" : "  ERRADO");
        // The Dope Sheet lists them by name
        AnimChannels ch;
        anim_channels_init(&ch);
        AnimFilter f = { 0 };
        f.layer = -1;
        f.all_bones = true;
        f.object = -1;
        anim_channels_build(&ch, s, &f, true, false);
        int found = 0;
        for (int r = 0; r < ch.row_count; r++)
            if (ch.rows[r].kind == AROW_CURVE && ch.rows[r].object == cube && ch.rows[r].curve->channel == CH_PROP) found++;
        anim_channels_free(&ch);
        if (found < 6) bad++;
        sm_log("animprop: Dope Sheet com %d canais das propriedades do cubo%s", found, found >= 6 ? "" : "  ERRADO");
        float r[4] = { 80, 120, 900, 420 };
        flt = app_float_open(app, ED_DOPESHEET, NULL, r);
        return true;
    }
    if (step < 52) return true; // the Dope Sheet draws the channels for a few frames
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    for (int i = 0; i < TL_MAX_FLOATS; i++) // the driver editor Ctrl+D opened
        if (app->floats[i].used && app->floats[i].editor == ED_GRAPH) app->floats[i].used = false;
    app_undo_goto(app, base_pos);
    app_set_frame(app, 1);
    bool gone = s->object_count <= cube && (light >= s->object_count || rig_driver_find(s, light, "", CH_PROP, "data.energy") < 0);
    if (!gone) bad++;
    sm_log("animprop: desfazer tira o cubo, as chaves e o driver%s", gone ? "" : "  ERRADO");
    sm_log(bad ? "animprop: FALHOU (%d coisa(s) fora do esperado)" : "animprop: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
