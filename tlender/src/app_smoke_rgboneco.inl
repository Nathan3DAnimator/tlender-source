// TLENDER_SMOKE=rgboneco (PC): the Mocap tab's "Boneco 3D" in the running program, on a result RGB MoCap's engine already
// made (TLENDER_MOCAP_BODY_PROJECT=<model project>, TLENDER_MOCAP_BODY_KIND): the result goes into the scene as the tab
// puts it (the armature and, with the box on, its boneco), seen at a few frames; the box off takes the boneco away and on
// brings it back; TLENDER_MOCAP_BODY_PEOPLE="<take project>;<take project>": two people, each with its boneco in its
// color; TLENDER_MOCAP_BODY_FBX=<an FBX RGB MoCap exported from that project>: imported, and "Pôr o boneco" finds the
// project (under the home that holds it) and puts it on. TLENDER_MOCAP_HOME: the engine folder of this run (the
// preferences are not saved). TLENDER_SMOKE_SHOT_DIR=<folder>: pictures (only while the window is in front)
// rgboneco_<n>.png; TLENDER_SMOKE_HOLD_S=<s> keeps each moment on screen. Ends "rgboneco: OK" or "rgboneco: FALHOU".
#include "mocap_engine_body.h"
#include "ui_mocap_engine_body.h"

static void rgboneco_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED)) {
        sm_log("rgboneco: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window(app->window, &w, &h);
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/rgboneco_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rgboneco: foto %s", path);
}

static bool rgboneco_fail(const char* why) {
    sm_log("rgboneco: %s", why);
    sm_log("rgboneco: FALHOU");
    return false;
}

// The armature and its bonecos selected and framed in the 3D view
static void rgboneco_frame(App* app, const int* arms, int n) {
    Scene* s = &app->scene;
    scene_deselect_all(s);
    for (int i = 0; i < n; i++) {
        if (arms[i] < 0) continue;
        s->objects[arms[i]].selected = true;
        s->active = arms[i];
        int kids[4], k = mocap_body_children(s, arms[i], kids, 4);
        for (int c = 0; c < k && c < 4; c++) s->objects[kids[c]].selected = true;
    }
    app_frame_selected(app);
}

// Objects are found again by name: deleting a boneco moves the indices after it
static int rgboneco_named(App* app, const char* name) {
    for (int i = 0; i < app->scene.object_count; i++)
        if (!strcmp(app->scene.objects[i].name, name)) return i;
    return -1;
}

static int rgboneco_kids(App* app, int arm) {
    int kids[4];
    return arm >= 0 ? mocap_body_children(&app->scene, arm, kids, 4) : 0;
}

static bool rgboneco_step(App* app, int step) {
    (void)step;
    static int stage = 0, shots = 0, arm = -1, people[2] = { -1, -1 };
    static char pname[2][64];
    static double hold_until = 0, hold_s = -1, t0 = 0;
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    if (tl_time_seconds() < hold_until) return true;
    MocapSession* ms = ui_mocap_engine_session();
    Scene* s = &app->scene;
    const char* project = getenv("TLENDER_MOCAP_BODY_PROJECT");
    const char* kind = getenv("TLENDER_MOCAP_BODY_KIND");
    if (!kind || !kind[0]) kind = "corrected_initial";
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        const char* home = getenv("TLENDER_MOCAP_HOME"); // only this run (the preferences are not saved)
        if (home && home[0]) snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", home);
        app_set_workspace(app, WS_MOCAP);
        sm_log("rgboneco: aba Mocap aberta");
        stage++;
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 1: // the result as "Reconstruir 3D" leaves it: the tab's tick puts it in the scene
        if (!project || !project[0]) return rgboneco_fail("falta TLENDER_MOCAP_BODY_PROJECT");
        snprintf(ms->project, sizeof ms->project, "%s", project);
        snprintf(ms->kind, sizeof ms->kind, "%s", kind);
        ms->set.fit_image = false;
        ms->state = MS_DONE;
        ms->result_ready = true;
        ms->result_serial++;
        t0 = tl_time_seconds();
        stage++;
        return true;
    case 2: {
        arm = ui_mocap_engine_object();
        if (arm < 0) return tl_time_seconds() - t0 < 60 ? true : rgboneco_fail("o resultado não foi para a cena");
        int kids[4], n = mocap_body_children(s, arm, kids, 4);
        if (n != 1) return rgboneco_fail("a armature do resultado ficou sem o boneco");
        const Mesh* m = &s->meshes[s->objects[kids[0]].mesh];
        sm_log("rgboneco: %s com o boneco %s (%u vértices, %d grupos, %d material) em %.1f s", s->objects[arm].name, s->objects[kids[0]].name,
               m->vert_count, m->vgroup_count, object_material(&s->objects[kids[0]], 0) >= 0, tl_time_seconds() - t0);
        rgboneco_frame(app, &arm, 1);
        stage++;
        return true;
    }
    case 3: // the boneco at a few frames
        if (shots <= 3) {
            char n[32];
            snprintf(n, sizeof n, "1_quadro_%d", s->frame_current);
            if (shots > 0) rgboneco_shot(app, n); // the frame set on the last call, drawn since
            if (shots == 3) {
                shots++;
                return true;
            }
            app_set_frame(app, s->frame_start + (s->frame_end - s->frame_start) * (shots + 1) / 4);
            shots++;
            hold_until = tl_time_seconds() + fmax(hold_s, 1.0);
            return true;
        }
        stage++;
        return true;
    case 4: // the box off: the boneco goes away
        ui_mocap_body_set(app, false, true);
        if (rgboneco_kids(app, arm)) return rgboneco_fail("a caixa desligada não tirou o boneco");
        sm_log("rgboneco: caixa desligada: só a armature");
        hold_until = tl_time_seconds() + fmax(hold_s, 1.0);
        stage++;
        return true;
    case 5:
        rgboneco_shot(app, "2_sem_boneco");
        ui_mocap_body_set(app, true, true);
        if (rgboneco_kids(app, arm) != 1) return rgboneco_fail("a caixa ligada de novo não trouxe o boneco");
        sm_log("rgboneco: caixa ligada: o boneco de volta (do cache)");
        stage++;
        return true;
    case 6: { // two people, each its boneco in its color
        const char* pp = getenv("TLENDER_MOCAP_BODY_PEOPLE");
        if (!pp || !pp[0]) {
            stage = 8;
            return true;
        }
        char list[2100];
        snprintf(list, sizeof list, "%s", pp);
        char* second = strchr(list, ';');
        if (!second) return rgboneco_fail("TLENDER_MOCAP_BODY_PEOPLE: dois projetos separados por ;");
        *second++ = 0;
        const char* takes[2] = { list, second };
        static const float colors[2][3] = { { 0.88f, 0.48f, 0.37f }, { 0.24f, 0.52f, 0.78f } };
        for (int t = 0; t < 2; t++) {
            MocapRigMotion mo;
            char err[512];
            if (!mocap_rig_motion_load(takes[t], kind, &mo, err, sizeof err)) return rgboneco_fail(err);
            char name[64];
            snprintf(name, sizeof name, "Pessoa %d", t + 1);
            MocapRigSceneOptions o = { name, 1, true, true };
            int obj = mocap_rig_motion_to_scene(s, &mo, &o, err, sizeof err);
            mocap_rig_motion_free(&mo);
            if (obj < 0) return rgboneco_fail(err);
            Object* ob = &s->objects[obj];
            ob->loc.x += 1.5f + 1.2f * (float)t; // beside the first result
            ob->color[0] = colors[t][0], ob->color[1] = colors[t][1], ob->color[2] = colors[t][2];
            scene_update_world(s);
            ui_mocap_body_result(app, obj, takes[t], kind, s->objects[obj].color, true);
            people[t] = obj;
            snprintf(pname[t], sizeof pname[t], "%s", s->objects[obj].name);
            if (rgboneco_kids(app, obj) != 1) return rgboneco_fail("uma das pessoas ficou sem o boneco");
        }
        app_evaluate(app);
        int all[3] = { arm, people[0], people[1] };
        rgboneco_frame(app, all, 3);
        sm_log("rgboneco: duas pessoas, cada uma com o seu boneco na cor dela");
        hold_until = tl_time_seconds() + fmax(hold_s, 1.0);
        stage++;
        return true;
    }
    case 7:
        rgboneco_shot(app, "3_pessoas");
        ui_mocap_body_set(app, true, false); // "Em cada pessoa" off: only the single result keeps its boneco
        people[0] = rgboneco_named(app, pname[0]), people[1] = rgboneco_named(app, pname[1]);
        if (rgboneco_kids(app, people[0]) || rgboneco_kids(app, people[1]) || rgboneco_kids(app, arm) != 1)
            return rgboneco_fail("\"Em cada pessoa\" desligado não tirou só os das pessoas");
        ui_mocap_body_set(app, true, true);
        people[0] = rgboneco_named(app, pname[0]), people[1] = rgboneco_named(app, pname[1]);
        if (rgboneco_kids(app, people[0]) != 1 || rgboneco_kids(app, people[1]) != 1) return rgboneco_fail("os bonecos das pessoas não voltaram");
        sm_log("rgboneco: \"Em cada pessoa\" desligado e ligado: os bonecos das pessoas saem e voltam");
        stage++;
        return true;
    case 8: { // an FBX RGB MoCap exported from the project: "Pôr o boneco"
        const char* fbx = getenv("TLENDER_MOCAP_BODY_FBX");
        if (!fbx || !fbx[0]) {
            stage = 10;
            return true;
        }
        const IoFormat* f = io_format_for_path(fbx);
        int first = s->object_count;
        IoImportOptions o;
        if (f) io_format_defaults(f, &o, NULL);
        bool imported = f && app_import_format(app, f->id, fbx, &o, NULL, NULL, 0);
        int fa = -1;
        for (int i = first; imported && i < s->object_count; i++)
            if (s->objects[i].type == OBJ_ARMATURE) fa = i;
        if (fa < 0) return rgboneco_fail("o FBX não importou uma armature");
        // the home that holds the project: its path before /projects/
        char home[1024];
        snprintf(home, sizeof home, "%s", project);
        for (char* p = home; *p; p++)
            if (*p == '\\') *p = '/';
        char* cut = strstr(home, "/projects/");
        if (cut) *cut = 0;
        char fp[1024], fk[64], err[600];
        double t1 = tl_time_seconds();
        int body = mocap_body_attach_imported(s, fa, home, fp, sizeof fp, fk, sizeof fk, err, sizeof err);
        if (body < 0) return rgboneco_fail(err);
        sm_log("rgboneco: FBX importado (%s) e Pôr o boneco: projeto %s (%s) em %.1f s", s->objects[fa].name, fp, fk, tl_time_seconds() - t1);
        undo_push(app, N_("Boneco 3D"));
        app_evaluate(app);
        // only the FBX's armature in sight
        for (int i = 0; i < s->object_count; i++) s->objects[i].hide = i != fa && i != body;
        rgboneco_frame(app, &fa, 1);
        app_set_frame(app, s->frame_start + (s->frame_end - s->frame_start) / 2);
        hold_until = tl_time_seconds() + fmax(hold_s, 1.0);
        stage++;
        return true;
    }
    case 9:
        rgboneco_shot(app, "4_fbx");
        for (int i = 0; i < s->object_count; i++) s->objects[i].hide = false;
        stage++;
        return true;
    default:
        sm_log("rgboneco: OK");
        return false;
    }
}
