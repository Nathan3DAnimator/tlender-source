// TLENDER_SMOKE=rgchars (onda RG 3: the retarget onto the user's own characters) in the running program: the character
// TLENDER_RG_CHAR (a .tlend opened or an .fbx imported), the motion TLENDER_RG_SOURCE (an RGB MoCap project folder, its
// corrected_initial result put in the scene as the Mocap tab does; or an FBX of the RGB MoCap; required: the
// project is the user's), the Retarget window with its defaults (the target guessed), "Bake" into a new action, then
// pictures of the Tlender window (TLENDER_SMOKE_SHOT_DIR, PrintWindow) at frames through the clip, or at the frames of
// TLENDER_RG_FRAMES ("1,62,93"): <tag>_qNNN.png. TLENDER_RG_TARGET names the target; TLENDER_RG_FK ticks "Switch the rig to FK".
// Ends "rgchars: OK" or "rgchars: FALHOU". Nothing of the user's files is written.
#include "mocap_engine_scene.h"

static bool rgchars_step(App* app, int step) {
    (void)step;
    static int stage = 0, bad = 0, src = -1, shot_k = 0;
    static double hold_until = 0;
    static const char* shot;
    static char shot_name[64];
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    if (tl_time_seconds() < hold_until) return true;
    if (shot) {
        rgretarget_shot(app, shot);
        shot = NULL;
    }
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* path = getenv("TLENDER_RG_CHAR");
        bool ok = path && path[0];
        if (ok && strstr(path, ".tlend")) ok = app_open_path(app, path);
        else if (ok && strstr(path, ".blend")) { // a Blender file (the Rigify rig of the tests)
            BlendImportOptions bo;
            blend_import_options_default(&bo);
            char rep[256] = "";
            ok = app_import_blend(app, path, &bo, rep, sizeof rep);
        } else if (ok) {
            const IoFormat* f = io_format_for_path(path);
            IoImportOptions o;
            if (f) io_format_defaults(f, &o, NULL);
            ok = f && app_import_format(app, f->id, path, &o, NULL, NULL, 0);
        }
        ui_retarget_window_close(app);
        app_set_workspace(app, WS_ANIMATION);
        sm_back_to_object(app);
        if (!ok) bad++;
        sm_log("rgchars: personagem %s %s (%d objetos)", path ? path : "(TLENDER_RG_CHAR vazio)", ok ? "aberto" : "NÃO ABRIU", s->object_count);
        stage = ok ? 1 : 99;
        hold_until = tl_time_seconds() + 0.3;
        return true;
    }
    case 1: {
        const char* path = getenv("TLENDER_RG_SOURCE");
        if (!path || !path[0]) { // no default: the project folder is the user's (<engine folder>\projects\<name>\exmr)
            sm_log("rgchars: TLENDER_RG_SOURCE vazio (a pasta do projeto do RGB MoCap)  FALHOU");
            bad++;
            stage = 99;
            return true;
        }
        char err[256] = "";
        src = -1;
        if (strstr(path, ".fbx")) {
            const IoFormat* f = io_format_for_path(path);
            IoImportOptions o;
            int first = s->object_count;
            if (f) io_format_defaults(f, &o, NULL);
            if (f && app_import_format(app, f->id, path, &o, NULL, NULL, 0))
                for (int i = first; i < s->object_count; i++)
                    if (object_armature(s, &s->objects[i])) src = i;
        } else {
            MocapRigMotion m;
            memset(&m, 0, sizeof m);
            if (mocap_rig_motion_load(path, "corrected_initial", &m, err, sizeof err)) {
                MocapRigSceneOptions o;
                memset(&o, 0, sizeof o);
                o.name = "Mocap ExMR";
                o.set_fps = o.set_range = true;
                src = mocap_rig_motion_to_scene(s, &m, &o, err, sizeof err);
                mocap_rig_motion_free(&m);
            }
        }
        // TLENDER_RG_TARGET: the target by its object's name (a file with no skinned mesh: the Rigify rig), else guessed
        int want_dst = -1;
        const char* tname = getenv("TLENDER_RG_TARGET");
        for (int i = 0; tname && tname[0] && i < s->object_count; i++)
            if (strcmp(s->objects[i].name, tname) == 0) want_dst = i;
        if (src >= 0) ui_retarget_window_open(app, src, want_dst);
        if (getenv("TLENDER_RG_FK")) j->rig_to_fk = true; // "Switch the rig to FK" ticked in the window
        bool ok = src >= 0 && ui_retarget_window_is_open() && j->src == src && j->dst >= 0 && rtjob_ready(j, s);
        int counts[RTJ_ROLE_STATE_COUNT] = { 0 };
        if (j->dst >= 0) rtjob_role_counts(s, j->dst, src, counts);
        if (!ok) bad++;
        sm_log("rgchars: movimento %s: origem %d, destino %d \"%s\" (repouso %s); papéis do destino: %d verdes, %d amarelos, %d vermelhos; modo %s%s%s",
               path, src, j->dst, j->dst >= 0 ? s->objects[j->dst].name : "-", j->rest_dst, counts[RTJ_ROLE_OK], counts[RTJ_ROLE_DOUBT],
               counts[RTJ_ROLE_MISSING], TR(retarget_mode_name(j->params.mode)), err[0] ? "; " : "", err);
        stage = ok ? 2 : 99;
        const char* tag = getenv("TLENDER_RG_TAG");
        snprintf(shot_name, sizeof shot_name, "%s_janela", tag && tag[0] ? tag : "personagem");
        shot = shot_name;
        hold_until = tl_time_seconds() + 0.5;
        return true;
    }
    case 2: {
        RetargetReport rep;
        memset(&rep, 0, sizeof rep);
        int frames = ui_retarget_window_bake(app, &rep);
        int dst = j->dst;
        ui_retarget_window_close(app);
        ui_retarget_source_beside(app, dst);
        // the character and the motion in sight: the other armatures hidden (a skin skeleton that follows the rig)
        // and whatever is not the character's (the startup scene's cube): a mesh stays when the target, or the skin
        // skeleton that follows it, deforms it or carries it
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (i == src || i == dst) continue;
            int arm = o->deform_armature >= 0 ? o->deform_armature : o->parent;
            for (int up = 0; arm >= 0 && up < 8 && !object_armature(s, &s->objects[arm]); up++) arm = s->objects[arm].parent;
            bool mine = o->type == OBJ_MESH && arm >= 0 && (arm == dst || rtjob_driver(s, arm) == dst);
            if (!mine) s->objects[i].hide = true;
        }
        app_set_object_selection(app, dst, false);
        for (int i = 0; i < s->object_count; i++) // the character's meshes and the motion's skeleton beside it
            if (i == src || (s->objects[i].type == OBJ_MESH && !s->objects[i].hide)) app_set_object_selection(app, i, true);
        app_frame_selected(app);
        // from the front, close; the character's own bones (its controls' shapes) hidden so its mesh reads
        view3d_axis_view(&app->view, 1, false);
        app->view.dist *= 0.75f;
        if (getenv("TLENDER_RG_HIDE_RIG")) s->objects[dst].hide = true;
        bool ok = frames > 0 && rep.bones_keyed > 0;
        if (!ok) bad++;
        sm_log("rgchars: assado em ação nova: %d quadros, %d ossos com keys, pés segurados %d e %d quadros, %.2f ms por quadro%s", frames, rep.bones_keyed,
               rep.contact_frames[0], rep.contact_frames[1], rep.ms_per_frame, ok ? "" : "  ERRADO");
        shot_k = 0;
        stage = 3;
        hold_until = tl_time_seconds() + 0.3;
        return true;
    }
    case 3: {
        // pictures through the clip
        // TLENDER_RG_FRAMES: the frames to picture ("1,62,93"), else six through the clip
        static const float at[6] = { 0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f };
        int want[8], nwant = 0;
        const char* list = getenv("TLENDER_RG_FRAMES");
        for (const char* p = list; p && *p && nwant < 8;) {
            char* end;
            long v = strtol(p, &end, 10);
            if (end == p) break;
            want[nwant++] = (int)v;
            p = *end ? end + 1 : end;
        }
        if (shot_k >= (nwant ? nwant : 6)) {
            stage = 99;
            return true;
        }
        int f = nwant ? want[shot_k] : j->frame_start + (int)lroundf(at[shot_k] * (float)(j->frame_end - j->frame_start));
        app_set_frame(app, f);
        app_evaluate(app);
        const char* tag = getenv("TLENDER_RG_TAG");
        snprintf(shot_name, sizeof shot_name, "%s_q%03d", tag && tag[0] ? tag : "personagem", f);
        shot = shot_name;
        shot_k++;
        hold_until = tl_time_seconds() + 0.6;
        return true;
    }
    default:
        sm_log(bad ? "rgchars: FALHOU (%d coisa(s) fora do esperado)" : "rgchars: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
}
