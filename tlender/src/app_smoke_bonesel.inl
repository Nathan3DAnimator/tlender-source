// TLENDER_SMOKE=bonesel (22/11/2026): the user's scene (TLENDER_SMOKE_FILE) in the running program, for a look at the
// window (tools/smoke_bonesel.ps1 photographs only Tlender's window when its log says so): Pose Mode on the first
// armature with a few bones selected (the selected bones' thicker, lighter wires), then the timeline played from the
// first frame (the wires on Dynamic / Heavy Chain colliding, the fur of the hands following them). Each "foto:" line
// waits ~2 s for the photo. Nothing is saved. Ends "bonesel: OK" or "bonesel: FALHOU".
static bool bonesel_step(App* app, int step) {
    (void)step;
    static int stage = 0, wait = 0, arm = -1, frame = 0;
    Scene* s = &app->scene;
    const char* sel = getenv("TLENDER_SMOKE_BONES"); // comma separated, e.g. "Wire.002,Hand.R"
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* path = getenv("TLENDER_SMOKE_FILE");
        if (!path || !app_open_path(app, path)) {
            sm_log("bonesel: não abriu %s", path ? path : "(TLENDER_SMOKE_FILE vazio)");
            stage = 99;
            return true;
        }
        app->modified = false;
        sm_log("bonesel: abriu %s (%d objetos)", path, s->object_count);
        stage = 1;
        return true;
    }
    case 1: {
        if (++wait < 60) return true; // the first frames: shaders, caches
        wait = 0;
        for (int i = 0; i < s->object_count && arm < 0; i++)
            if (s->objects[i].type == OBJ_ARMATURE) arm = i;
        if (arm < 0) {
            stage = 99;
            return true;
        }
        app_set_frame(app, s->frame_start);
        app_set_object_selection(app, arm, false);
        app_set_mode(app, MODE_POSE);
        Armature* a = object_armature(s, &s->objects[arm]);
        armature_select_all(a, 1, false);
        int n = 0;
        if (sel) {
            char buf[256];
            snprintf(buf, sizeof buf, "%s", sel);
            for (char* t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
                int b = armature_find_bone(a, t);
                if (b < 0) continue;
                a->bones[b].select = a->bones[b].select_head = a->bones[b].select_tail = true;
                a->active = b;
                n++;
            }
        }
        a->revision++;
        // for the photo (nothing is saved): the bones over the meshes, the hair objects shown
        app->view.show_bones = true;
        app->view.bones_over = true;
        app->view.bones_over_alpha = 0.6f;
        int shown = 0;
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].type == OBJ_HAIR && !s->objects[i].visible) s->objects[i].visible = true, shown++;
        sm_log("bonesel: Modo Pose em %s, %d ossos selecionados; ossos por cima, %d hairs mostrados", s->objects[arm].name, n, shown);
        sm_log("foto: selecao");
        stage = 2;
        return true;
    }
    case 2:
        if (++wait < 150) return true; // ~2 s for the photo
        wait = 0;
        frame = s->frame_start;
        stage = 3;
        return true;
    case 3: // played frame by frame, photos at a few frames
        app_set_frame(app, ++frame);
        if (frame == s->frame_start + 60 || frame == s->frame_start + 120 || frame == s->frame_start + 180) {
            sm_log("foto: quadro%d", frame);
            stage = 4;
        }
        if (frame >= s->frame_end || frame >= s->frame_start + 200) stage = 5;
        return true;
    case 4:
        if (++wait < 150) return true;
        wait = 0;
        stage = 3;
        return true;
    case 5:
        sm_log("bonesel: OK");
        app->modified = false;
        stage = 100;
        return false;
    case 99:
        sm_log("bonesel: FALHOU");
        stage = 100;
        return false;
    default: return false;
    }
}
