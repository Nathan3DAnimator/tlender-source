// TLENDER_SMOKE=mocaptab (MC11, the Mocap tab): the tab opened in the running program and its six steps walked as a
// user does, with videos of the bench (TLENDER_MOCAP_BENCH: a folder of mocap_bench, default mocap_bench/corpo/humano;
// its cam0..cam3, and the drone when TLENDER_MOCAP_DRONE=1), each step opened by a click on it (it starts by itself),
// waited for and shown done, then Aplicar onto the new skeleton. TLENDER_SMOKE_HOLD_S=<seconds> keeps every finished
// step on screen that long (screenshots; the program draws hundreds of frames a second, so frames would be too short).
// TLENDER_MOCAP_VIDEOS="a.mp4;b.mp4": the user's own videos instead of the bench (the roles as the analysis suggests,
// the face tracked); TLENDER_MOCAP_TIME=<s>: the moment shown. TLENDER_SMOKE_SHOT_DIR=<folder>: a picture of the window
// (only the window, and only while it is in front: GLFW_FOCUSED) of every finished step, mocaptab_<step>.png.
// TLENDER_MOCAP_SCENE=<file.blend|.tlend>: a demonstration onto the user's character: the file opened first, Aplicar
// onto its rig (body and face, chosen in the step's lists), then the animation played in the Animation tab; a caption at
// the top of the window says what each moment is (what the user would click).
// Ends "mocaptab: OK" or "mocaptab: FALHOU".
#include <GLFW/glfw3.h>
#include "bugreport.h"
#include "image.h"
#include "mocap_wizard.h"

static char g_mt_caption[400];

static void mocaptab_caption(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_mt_caption, sizeof g_mt_caption, fmt, ap);
    va_end(ap);
    sm_log("mocaptab: [legenda] %s", g_mt_caption);
}

// The caption over everything, at the top of the window (drawn every frame while the smoke runs)
static void mocaptab_draw_caption(App* app) {
    if (!g_mt_caption[0]) return;
    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale > 0 ? app->ui_scale : 1.0f, size = 22.0f * sc, wrap = io->DisplaySize.x * 0.7f;
    ImVec2_c ts = ImFont_CalcTextSizeA(igGetFont(), size, 1e9f, wrap, g_mt_caption, NULL, NULL);
    float x = (io->DisplaySize.x - ts.x) * 0.5f, y = io->DisplaySize.y * 0.40f, pad = 14.0f * sc;
    ImDrawList_AddRectFilled(dl, V2(x - pad, y - pad), V2(x + ts.x + pad, y + ts.y + pad), 0xE0201810, 8.0f * sc, 0);
    ImDrawList_AddRect(dl, V2(x - pad, y - pad), V2(x + ts.x + pad, y + ts.y + pad), 0xFF40C0FF, 8.0f * sc, 2.0f, 0);
    ImDrawList_AddText_FontPtr(dl, igGetFont(), size, V2(x, y), 0xFFFFFFFF, g_mt_caption, NULL, wrap, NULL);
}

static void mocaptab_shot_named(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED)) {
        sm_log("mocaptab: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window(app->window, &w, &h);
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/mocaptab_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("mocaptab: foto %s", path);
}

static void mocaptab_shot(App* app, int step) {
    char n[16];
    snprintf(n, sizeof n, "%d", step + 1);
    mocaptab_shot_named(app, n);
}

static const char* const k_mt_step_say[MW_STEP_COUNT] = {
    "Passo 1, Fontes: o vídeo entra arrastando para a janela (ou Adicionar vídeos). A análise roda sozinha e sugere o papel "
    "(Corpo, Rosto ou Os dois).",
    "Passo 2, Sincronizar: com um vídeo só, nada a acertar. Com vários, eles se alinham pelo som, pela luz e pelo movimento.",
    "Passo 3, Calibrar: uma câmera só. O chão, a altura da câmera e a profundidade saem do próprio rastreio.",
    "Passo 4, Rastrear: o esqueleto 3D do corpo, a malha do rosto sobre o vídeo e a cabeça de prévia. O que não aparece no "
    "vídeo fica parado.",
    "Passo 5, Limpar: os pés travam no chão, os golpes ficam nítidos e o tremor sai.",
    "Passo 6, Aplicar.",
};

static bool mocaptab_step(App* app, int step) {
    (void)step;
    static int stage = 0, failures = 0, play_shots = 0;
    static double t_start = 0, hold_until = 0, hold_s = -1;
    static int shown = 0; // the finished step was logged and is on screen (Aplicar: 1 chosen, 2 applying)
    MocapWizard* W = ui_mocap_wizard();
    const char* scene_path = getenv("TLENDER_MOCAP_SCENE");
    bool demo = scene_path && scene_path[0];
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    if (tl_time_seconds() < hold_until) return true;
    char desc[512];
    switch (stage) {
    case 0: {
        ui_splash_dismiss(); // the welcome screen out of the way
        if (demo && !shown) { // the character first, as File > Open
            mocaptab_caption("Abrindo o personagem: Arquivo > Importar > Blender (.blend) > %s", scene_path);
            shown = true;
            hold_until = tl_time_seconds() + fmin(hold_s, 3.0);
            return true;
        }
        if (demo) {
            // an empty scene first (the default cube, camera and light out), as File > New > Empty
            for (int o = 0; o < app->scene.object_count; o++) app->scene.objects[o].selected = true;
            if (app->scene.object_count) app_delete_selected_objects(app);
            size_t L = strlen(scene_path);
            bool blend = L > 6 && (scene_path[L - 5] == 'b' || scene_path[L - 5] == 'B') && strstr(scene_path + L - 6, "lend") != NULL;
            char rep[512] = "";
            bool ok = blend ? app_import_blend(app, scene_path, NULL, rep, sizeof rep) : app_open_path(app, scene_path); // .blend: File > Import
            if (blend) sm_log("mocaptab: importar .blend: %s", rep);
            sm_log("mocaptab: %s %s (%d objetos)", scene_path, ok ? "aberto" : "NÃO abriu", app->scene.object_count);
            if (!ok) {
                sm_log("mocaptab: FALHOU");
                return false;
            }
            shown = false;
        }
        app_set_workspace(app, WS_MOCAP);
        bool has = false;
        Screen* sc = app_screen(app);
        for (int n = 0; sc && n < SCREEN_MAX_NODES; n++)
            if (sc->n[n].used && sc->n[n].split == SPLIT_NONE && sc->n[n].editor == ED_MOCAP) has = true;
        sm_log("mocaptab: aba Mocap aberta (%s), editor do assistente %s", app->ws.tabs[app->ws_active].name, has ? "na tela" : "FALTANDO");
        failures += !has;
        if (demo) {
            mocaptab_caption("Aba Mocap (no topo da janela). Os 6 passos ficam na barra de cima; \"Fazer tudo\" roda todos.");
            hold_until = tl_time_seconds() + hold_s;
        }
        stage++;
        return true;
    }
    case 1: {
        const char* mine = getenv("TLENDER_MOCAP_VIDEOS");
        if (mine && mine[0]) {
            char list[2048];
            snprintf(list, sizeof list, "%s", mine);
            int added = 0;
            for (char* tok = strtok(list, ";"); tok; tok = strtok(NULL, ";")) {
                char err[256] = "";
                if (ui_mocap_add_video(tok, err, sizeof err) >= 0) added++;
                else sm_log("mocaptab: %s: %s", tok, err);
            }
            sm_log("mocaptab: %d vídeo(s) do usuário no take", added);
            if (!added) return false;
            if (demo) mocaptab_caption("%s", k_mt_step_say[0]);
            ui_mocap_open_step(MW_STEP_SOURCES);
            t_start = tl_time_seconds();
            stage++;
            return true;
        }
        const char* dir = getenv("TLENDER_MOCAP_BENCH");
        if (!dir) dir = "mocap_bench/corpo/humano";
        const char* names[5] = { "cam0", "cam1", "cam2", "cam3", "drone" };
        int want = getenv("TLENDER_MOCAP_DRONE") ? 5 : 4, added = 0;
        for (int i = 0; i < want; i++) {
            char path[1100], err[256] = "";
            snprintf(path, sizeof path, "%s/%s.mp4", dir, names[i]);
            int k = ui_mocap_add_video(path, err, sizeof err);
            if (k >= 0) {
                added++;
                if (i == 4) W->src[k].moving = true;
            } else {
                sm_log("mocaptab: %s: %s", path, err);
            }
        }
        W->set.face = false; // the bench's body cameras show no face to track
        sm_log("mocaptab: %d vídeo(s) do banco no take (%s)", added, dir);
        if (!added) {
            sm_log("mocaptab: FALHOU (sem os vídeos do banco)");
            return false;
        }
        ui_mocap_open_step(MW_STEP_SOURCES);
        t_start = tl_time_seconds();
        stage++;
        return true;
    }
    default: {
        // stages 2..6: wait for the step shown, show it done, then open the next one (as a click on it); 7: Aplicar
        int s = stage - 2;
        if (s < MW_STEP_APPLY) {
            if (mw_busy(W) || (s == MW_STEP_SOURCES && mw_needs_analysis(W) && W->state[s] != MW_FAILED)) {
                if (tl_time_seconds() - t_start > 900) {
                    sm_log("mocaptab: FALHOU (passo %d demorou mais de 15 min)", s + 1);
                    return false;
                }
                return true; // the job runs (the editor draws its progress)
            }
            if (!shown) {
                ui_mocap_describe(desc, sizeof desc);
                bool ok = W->state[s] == MW_DONE;
                sm_log("mocaptab: passo %d (%s) %s em %.1f s: %s | %s", s + 1, mw_step_label(s), ok ? "pronto" : "FALHOU",
                       tl_time_seconds() - t_start, W->report[s], desc);
                failures += !ok;
                if (!ok && s <= MW_STEP_TRACK) {
                    sm_log("mocaptab: FALHOU");
                    return false;
                }
                if (s >= MW_STEP_SYNC) W->time = getenv("TLENDER_MOCAP_TIME") ? atof(getenv("TLENDER_MOCAP_TIME")) : 2.4; // mid-walk
                if (demo) mocaptab_caption("%s", k_mt_step_say[s]);
                shown = true;
                hold_until = tl_time_seconds() + hold_s;
                return true;
            }
            if (hold_s > 0.5) mocaptab_shot(app, s); // after the hold: the step drawn (and the face preview built)
            shown = false;
            stage++;
            ui_mocap_open_step(s + 1);
            ui_mocap_set_step(s + 1);
            if (demo && s + 1 < MW_STEP_APPLY) mocaptab_caption("%s (rodando...)", k_mt_step_say[s + 1]);
            t_start = tl_time_seconds();
            return true;
        }
        if (stage == 7 && demo) { // Aplicar onto the user's character, chosen in the lists as a user does
            if (!shown) {
                bool found = ui_mocap_choose_character(app);
                mocaptab_caption(found ? "Passo 6, Aplicar: em \"Corpo\" escolha o seu personagem (aqui o Man_rig) e em \"Rosto\" o "
                                         "mesmo rig (os ossos do rosto e da língua dele). Deixe marcadas \"Camada de ajustes por cima\" "
                                         "e \"Menos chaves\". Depois clique em \"Aplicar numa camada nova\"."
                                       : "Passo 6, Aplicar: nenhum personagem na cena!");
                sm_log("mocaptab: personagem %s", found ? "escolhido" : "NÃO achado");
                if (!found) {
                    sm_log("mocaptab: FALHOU");
                    return false;
                }
                shown = true;
                hold_until = tl_time_seconds() + hold_s * 1.5;
                return true;
            }
            if (shown == 1) { // a frame with the caption on screen before the window stops while it applies
                mocaptab_shot_named(app, "6_escolha");
                mocaptab_caption("Aplicando no Man_rig... (o rosto em ossos leva cerca de um minuto; a janela fica parada)");
                shown = 2;
                hold_until = tl_time_seconds() + 1.0;
                return true;
            }
            char err[256] = "";
            bool ok = ui_mocap_apply_chosen(app, err, sizeof err);
            sm_log("mocaptab: passo 6 (Aplicar) %s: %s; corpo %d keys, rosto %d keys", ok ? "pronto" : "FALHOU", ok ? W->applied.message : err,
                   W->applied.body_keys, W->applied.face_keys);
            failures += !ok || W->applied.body_keys <= 0;
            mocaptab_caption(ok ? "Aplicado: %s Duas camadas: \"Mocap\" (a base, com o movimento) e \"Mocap ajustes\" por cima, "
                                  "vazia e ativa: o que você mexer à mão vai para ela, sem estragar o mocap."
                                : "Aplicar falhou: %s",
                             ok ? W->applied.message : err);
            shown = false;
            stage++;
            hold_until = tl_time_seconds() + hold_s;
            return true;
        }
        if (stage == 8 && demo) { // the result played in the Animation tab
            if (!shown) {
                mocaptab_shot_named(app, "6_aplicado");
                app_set_workspace(app, WS_ANIMATION);
                Scene* sc = &app->scene;
                if (W->applied.frames > 1) sc->frame_end = sc->frame_start + W->applied.frames - 1;
                app_set_frame(app, sc->frame_start);
                // the character fills the 3D view: its rig selected, View Selected (the rig's widget shapes lie elsewhere)
                for (int o = 0; o < sc->object_count; o++) sc->objects[o].selected = false;
                int rig = -1, body = -1;
                uint32_t most = 0;
                for (int o = 0; o < sc->object_count && rig < 0; o++) {
                    const Armature* ar = sc->objects[o].type == OBJ_ARMATURE ? object_armature(sc, &sc->objects[o]) : NULL;
                    if (ar && ar->charmap) rig = o;
                }
                for (int o = 0; rig >= 0 && o < sc->object_count; o++) { // its biggest skinned mesh: the body
                    const Object* ob = &sc->objects[o];
                    if (!object_has_mesh(ob) || !ob->deform_modifier || ob->deform_armature != rig) continue;
                    if (sc->meshes[ob->mesh].vert_count > most) most = sc->meshes[ob->mesh].vert_count, body = o;
                }
                (void)body; // the whole rig (a skinned mesh's rest bounds miss where the motion took it)
                int pick = rig;
                if (pick >= 0) sc->objects[pick].selected = true, sc->active = pick;
                app_frame_selected(app);
                // TLENDER_MOCAP_FACE_VIEW=1: the face close, from the front (the bones hidden), for a face take
                const Armature* ra = rig >= 0 ? object_armature(sc, &sc->objects[rig]) : NULL;
                int hb = ra && ra->charmap ? charmap_bone(ra, ra->charmap, CR_HEAD) : -1;
                if (getenv("TLENDER_MOCAP_FACE_VIEW") && hb >= 0) {
                    app_evaluate(app);
                    float hl = v3_len(v3_sub(ra->bones[hb].tail, ra->bones[hb].head));
                    vec3 h = mat4_mul_point(object_matrix(&sc->objects[rig]),
                                            v3_scale(v3_add(bone_pose_head(&ra->bones[hb]), bone_pose_tail(&ra->bones[hb])), 0.5f));
                    view3d_axis_view(&app->view, 1, false);
                    app->view.dist = 1.9f * hl;
                    app->view.target = v3_add(h, v3(0, 0, -0.3f * hl));
                    app->view.show_bones = false;
                    sc->objects[rig].selected = false;
                }
                app_toggle_play(app);
                mocaptab_caption("Na aba Animation: espaço toca. No painel Animation Layers: \"Mocap ajustes\" (ativa) para o polish; "
                                 "clique em \"Mocap\" para editar a base (criar ou apagar chaves). O take dá para aplicar de novo em outro "
                                 "personagem.");
                shown = true;
                play_shots = 0;
                hold_until = tl_time_seconds() + 3.0;
                return true;
            }
            // a few moments while it plays (TLENDER_MOCAP_PLAY_SHOTS=<n>: n of them, closer together)
            const char* ps = getenv("TLENDER_MOCAP_PLAY_SHOTS");
            int want = ps ? atoi(ps) : 4;
            if (want < 1) want = 1;
            if (want > 60) want = 60;
            if (play_shots < want) {
                char n[32];
                snprintf(n, sizeof n, "tocando_%02d", play_shots + 1);
                mocaptab_shot_named(app, n);
                sm_log("mocaptab: tocando, quadro %d", app->scene.frame_current);
                play_shots++;
                hold_until = tl_time_seconds() + (ps ? 0.7 : 4.0);
                return true;
            }
            app_toggle_play(app);
            shown = false;
            stage = 9;
            g_mt_caption[0] = 0;
            return true;
        }
        if (stage == 7) { // Aplicar, as the button with the defaults
            char err[256] = "";
            int before = app->scene.object_count;
            bool ok = ui_mocap_apply_default(app, err, sizeof err);
            int skel = -1;
            for (int o = 0; o < app->scene.object_count; o++)
                if (strncmp(app->scene.objects[o].name, "Mocap Tlender", 13) == 0) skel = o;
            sm_log("mocaptab: passo 6 (Aplicar) %s: %s; esqueleto %s, %d objeto(s) antes, %d depois, %d keys", ok ? "pronto" : "FALHOU",
                   ok ? W->applied.message : err, skel >= 0 ? app->scene.objects[skel].name : "(nenhum)", before, app->scene.object_count,
                   W->applied.body_keys);
            failures += !ok || skel < 0 || W->applied.body_keys <= 0;
            app_set_frame(app, 60); // the skeleton mid-walk in the 3D viewport
            stage++;
            hold_until = tl_time_seconds() + hold_s;
            return true;
        }
        ui_mocap_describe(desc, sizeof desc);
        sm_log("mocaptab: %s", desc);
        sm_log(failures ? "mocaptab: FALHOU" : "mocaptab: OK");
        return false;
    }
    }
}
