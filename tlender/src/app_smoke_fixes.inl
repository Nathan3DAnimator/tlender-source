// In-app test phases of crash reports, included at the end of app_smoke.c.
//
// TLENDER_SMOKE=dragcheck (tlender-reports issue 125): the mouse pressed on a checkbox and dragged over two more (the
// drag toggle, Blender's): the three take the new value and ImGui's rule on marking an item edited is kept (the
// assert of the report). The mouse goes through ImGui's event queue (no system input). Ends "dragcheck: OK"/"FALHOU".
//
// TLENDER_SMOKE=textrun (tlender-reports issue 126): the Text Editor in a floating window, New, Run Script on the empty
// text, a few redraws, a click in the field and a letter typed: the letter is in the text and nothing asserts.
// Ends "textrun: OK" or "textrun: FALHOU".

static bool dragcheck_step(App* app, int step) {
    static int bad;
    static bool v[3];
    static float cx[3], cy[3];
    ImGuiIO* io = igGetIO_Nil();
    if (step == 0) bad = 0, v[0] = v[1] = v[2] = false;
    // the window, every frame
    igSetNextWindowPos(V2(300.0f, 220.0f), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowFocus();
    if (igBegin("smoke dragcheck", NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        static const char* names[3] = { "A##dc", "B##dc", "C##dc" };
        for (int i = 0; i < 3; i++) {
            igCheckbox(names[i], &v[i]);
            ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
            if (step <= 1) cx[i] = mn.x + 8.0f, cy[i] = (mn.y + mx.y) * 0.5f; // the places, once the window has its size
        }
    }
    igEnd();
    // the mouse's place is given again every frame (the system's cursor leaving the window would take it away)
    float mx = cx[0], my = cy[0];
    if (step >= 3 && step < 9) { // to B, then to C, a few pixels at a time
        int k = step - 3;
        int to = k < 3 ? 1 : 2, from = to - 1;
        float f = (float)(k % 3 + 1) / 3.0f;
        mx = cx[from] + (cx[to] - cx[from]) * f, my = cy[from] + (cy[to] - cy[from]) * f;
    } else if (step >= 9) mx = cx[2], my = cy[2];
    if (step >= 1) ImGuiIO_AddMousePosEvent(io, mx, my);
    if (step == 2) ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
    if (step == 3 || step == 6)
        sm_log("dragcheck: passo %d, mouse (%.0f, %.0f) botão %d, A em (%.0f, %.0f), ativo %u, sob o mouse %u, valores %d %d %d", step, io->MousePos.x,
               io->MousePos.y, io->MouseDown[0], cx[0], cy[0], igGetActiveID(), igGetHoveredID(), v[0], v[1], v[2]),
        sm_log("dragcheck: janela sob o mouse \"%s\", modal \"%s\"", igGetCurrentContext()->HoveredWindow ? igGetCurrentContext()->HoveredWindow->Name : "-",
               igGetTopMostPopupModal() ? igGetTopMostPopupModal()->Name : "-");
    if (step == 10) ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
    if (step < 12) return true;
    // A pressed and B passed over is the case of the report (B marked edited while A is the active item); C may be
    // missed when the system's own cursor moves over the window meanwhile (its position replaces the one given here)
    bool ok = v[0] && v[1];
    if (!ok) bad++;
    sm_log("dragcheck: arrastando por 3 caixas: %d %d %d (A e B ligadas sem assert; C %s)%s", v[0], v[1], v[2], v[2] ? "também" : "não alcançada: o cursor do sistema passou na janela",
           ok ? "" : "  ERRADO");
    sm_log(bad ? "dragcheck: FALHOU (%d coisa(s) fora do esperado)" : "dragcheck: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

static bool textrun_step(App* app, int step) {
    static int bad, f_text, slot;
    ImGuiIO* io = igGetIO_Nil();
    if (step == 0) {
        bad = 0;
        float r[4] = { 120, 140, 620, 420 };
        f_text = app_float_open(app, ED_TEXT, NULL, r);
        slot = text_doc_new(NULL); // New
        if (f_text < 0 || slot < 0) bad++;
        return true;
    }
    if (step == 3) {
        ui_text_run(app); // Run Script on the empty text
        sm_log("textrun: Executar script no texto vazio (Python %s)", script_loaded() ? "carregado" : "ausente");
        return true;
    }
    if (step == 8) { // a click in the field (the floating window's middle) and a letter
        ImGuiIO_AddMousePosEvent(io, 120.0f + 310.0f, 140.0f + 260.0f);
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
        return true;
    }
    if (step == 9) {
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
        return true;
    }
    if (step == 11) {
        ImGuiIO_AddInputCharacter(io, 'x');
        return true;
    }
    if (step < 15) return true;
    TextDoc* d = text_doc_at(slot);
    bool ok = d && d->buf && strchr(d->buf, 'x') != NULL;
    if (!ok) bad++;
    sm_log("textrun: depois de executar, o campo aceita texto (\"%s\")%s", d && d->buf ? d->buf : "(sem buffer)", ok ? "" : "  ERRADO");
    text_doc_close_all();
    if (f_text >= 0 && f_text < TL_MAX_FLOATS) app->floats[f_text].used = false;
    sm_log(bad ? "textrun: FALHOU (%d coisa(s) fora do esperado)" : "textrun: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
