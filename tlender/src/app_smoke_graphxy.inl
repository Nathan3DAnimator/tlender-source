// TLENDER_SMOKE=graphxy: G and S of the Graph Editor constrained by X and Y, as Blender's. A cube with two keys of
// X Location (frame 1 value 0, frame 21 value 2), every key selected, the Graph Editor in a floating window; with the
// mouse over its curves, keys sent inside the program: G X and a move moves the keys only in time (the values stay); S Y
// and a move scales only the values (the frames stay); X during the move never deletes the keys. Undo takes it away.
// Ends "graphxy: OK" or "graphxy: FALHOU".
static struct {
    int bad, cube, flt, base_pos;
    float mx, my;
    BezKey k0[2];
} g_gx;

static void gx_key(ImGuiKey k) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiIO_AddKeyEvent(io, k, true);
    ImGuiIO_AddKeyEvent(io, k, false);
}

static FCurve* gx_curve(App* app) {
    Action* a = anim_object_action(&app->scene, g_gx.cube, 0, false);
    return a ? action_find_curve(a, "", CH_LOC_X, NULL) : NULL;
}

static bool graphxy_step(App* app, int step) {
    Scene* s = &app->scene;
    if (step == 0) {
        memset(&g_gx, 0, sizeof g_gx);
        g_gx.flt = -1;
        sm_back_to_object(app);
        app_set_workspace(app, WS_LAYOUT);
        g_gx.base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        g_gx.cube = s->object_count - 1;
        s->objects[g_gx.cube].loc.x = 0.0f;
        anim_key_object(s, g_gx.cube, 1.0f, KEY_LOC, 0, 0);
        s->objects[g_gx.cube].loc.x = 2.0f;
        anim_key_object(s, g_gx.cube, 21.0f, KEY_LOC, 0, 0);
        FCurve* c = gx_curve(app);
        for (int k = 0; c && k < c->count; k++) c->keys[k].select = KEY_SEL | KEY_SEL_LEFT | KEY_SEL_RIGHT;
        if (c) c->select = true;
        bool ok = c && c->count == 2;
        if (ok) memcpy(g_gx.k0, c->keys, sizeof g_gx.k0);
        else g_gx.bad++;
        undo_push(app, "graphxy: keys");
        float r[4] = { 60, 110, 1100, 520 };
        int id = app_float_open(app, ED_GRAPH, NULL, r); // its area id: the window is the one with that id
        for (int i = 0; i < TL_MAX_FLOATS; i++)
            if (app->floats[i].used && app->floats[i].area_id == id) g_gx.flt = i;
        if (g_gx.flt < 0) ok = false, g_gx.bad++;
        g_gx.mx = r[0] + r[2] * 0.7f;
        g_gx.my = r[1] + r[3] * 0.55f;
        app_smoke_hold_mouse(true, g_gx.mx, g_gx.my);
        sm_log("graphxy: cubo com 2 keys de X Location, Graph Editor flutuante%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 29) { // the window opens, frames its curves and gets the mouse
        if (step == 10 && g_gx.flt >= 0) app->floats[g_gx.flt].raise = true;
        app_smoke_hold_mouse(true, g_gx.mx, g_gx.my);
        return true;
    }
    if (step == 29 && g_gx.flt >= 0) {
        const FloatWindow* w = &app->floats[g_gx.flt];
        sm_log("graphxy: janela em %.0f,%.0f %.0fx%.0f (conteúdo %.0f,%.0f %.0fx%.0f), mouse %.0f,%.0f, editor sob o mouse %d", w->x, w->y, w->w, w->h,
               w->cx, w->cy, w->cw, w->ch, igGetIO_Nil()->MousePos.x, igGetIO_Nil()->MousePos.y, app->hover_editor);
        g_gx.mx = w->cx + w->cw * 0.7f; // over the curves (the channel list is on the left)
        g_gx.my = w->cy + w->ch * 0.55f;
        app_smoke_hold_mouse(true, g_gx.mx, g_gx.my);
        return true;
    }
    if (step == 30) { gx_key(ImGuiKey_G); return true; }
    if (step == 32) { gx_key(ImGuiKey_X); return true; }
    if (step == 34) { app_smoke_hold_mouse(true, g_gx.mx + 120.0f, g_gx.my - 80.0f); return true; }
    if (step == 37) { gx_key(ImGuiKey_Enter); return true; }
    if (step == 40) {
        FCurve* c = gx_curve(app);
        bool ok = c && c->count == 2 && fabsf(c->keys[0].value - g_gx.k0[0].value) < 1e-5f && fabsf(c->keys[1].value - g_gx.k0[1].value) < 1e-5f &&
                  c->keys[0].frame > g_gx.k0[0].frame + 0.5f && fabsf((c->keys[1].frame - c->keys[0].frame) - 20.0f) < 1e-3f;
        if (!ok) g_gx.bad++;
        sm_log("graphxy: G X: %d keys, quadros %.1f e %.1f (antes 1 e 21), valores %.3f e %.3f (antes 0 e 2)%s", c ? c->count : 0,
               c && c->count > 0 ? c->keys[0].frame : -1.0f, c && c->count > 1 ? c->keys[1].frame : -1.0f,
               c && c->count > 0 ? c->keys[0].value : -1.0f, c && c->count > 1 ? c->keys[1].value : -1.0f, ok ? "" : "  ERRADO");
        if (c && c->count == 2) memcpy(g_gx.k0, c->keys, sizeof g_gx.k0);
        app_smoke_hold_mouse(true, g_gx.mx, g_gx.my);
        return true;
    }
    if (step == 42) { gx_key(ImGuiKey_S); return true; }
    if (step == 44) { gx_key(ImGuiKey_Y); return true; }
    if (step == 46) { app_smoke_hold_mouse(true, g_gx.mx + 200.0f, g_gx.my - 150.0f); return true; }
    if (step == 49) { gx_key(ImGuiKey_Enter); return true; }
    if (step == 52) {
        FCurve* c = gx_curve(app);
        bool ok = c && c->count == 2 && fabsf(c->keys[0].frame - g_gx.k0[0].frame) < 1e-4f && fabsf(c->keys[1].frame - g_gx.k0[1].frame) < 1e-4f &&
                  fabsf((c->keys[1].value - c->keys[0].value) - (g_gx.k0[1].value - g_gx.k0[0].value)) > 0.05f;
        if (!ok) g_gx.bad++;
        sm_log("graphxy: S Y: quadros %.1f e %.1f (antes %.1f e %.1f), valores %.3f e %.3f (antes %.3f e %.3f)%s",
               c && c->count > 0 ? c->keys[0].frame : -1.0f, c && c->count > 1 ? c->keys[1].frame : -1.0f, g_gx.k0[0].frame, g_gx.k0[1].frame,
               c && c->count > 0 ? c->keys[0].value : -1.0f, c && c->count > 1 ? c->keys[1].value : -1.0f, g_gx.k0[0].value, g_gx.k0[1].value,
               ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 52) return true;
    app_smoke_hold_mouse(false, 0.0f, 0.0f);
    if (g_gx.flt >= 0 && g_gx.flt < TL_MAX_FLOATS) app->floats[g_gx.flt].used = false;
    app_undo_goto(app, g_gx.base_pos);
    sm_log(g_gx.bad ? "graphxy: FALHOU (%d coisa(s) fora do esperado)" : "graphxy: OK (%d coisa(s) fora do esperado)", g_gx.bad);
    return false;
}
