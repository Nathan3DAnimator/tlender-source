// TLENDER_SMOKE=mocap (MC1, mocap by video: sources and take): the window Janela > Mocap: fontes (teste) opened in
// the running program and drawn for a few frames, then the cameras it lists on this device are logged (the real webcam
// of the PC appears in the app). No camera is opened. Ends "mocap: OK" or "mocap: FALHOU".
static bool mocap_step(App* app, int step) {
    switch (step) {
    case 0:
        ui_mocap_sources_open(app);
        sm_log("mocap: janela Mocap: fontes (teste) aberta");
        return true;
    case 1:
    case 2:
    case 3:
    case 4:
    case 5:
        return true;
    default: {
        char names[1024];
        int n = ui_mocap_sources_listed(names, sizeof names);
        sm_log("mocap: %d câmera(s) listada(s) na janela: %s", n, n ? names : "(nenhuma)");
        sm_log(n >= 0 ? "mocap: OK" : "mocap: FALHOU");
        return false;
    }
    }
}
