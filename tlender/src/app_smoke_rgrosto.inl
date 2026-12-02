// TLENDER_SMOKE=rgrosto (onda RG 3: the face in the Retarget window and the saved profiles) in the running program: the
// character TLENDER_RG_CHAR (default the user's Woman.fbx, Auto-Rig Pro), the motion and the face of TLENDER_RG_SOURCE
// (an RGB MoCap project folder: its corrected_initial body and its face_capture.npz; required), the
// Retarget window on its Face part: the map made by itself, one expression tested on the character, a link by hand,
// "Save profile"; then the same rig imported again as a second character, chosen as the target: the profile applied by
// itself ("Perfil 'Meu Rig' aplicado"), Bake with the face, and the phone's layout. Pictures of the Tlender window
// (TLENDER_SMOKE_SHOT_DIR): rgretarget_rosto_*.png. Run it with APPDATA in a test folder: the profile goes to its
// library. Ends "rgrosto: OK" or "rgrosto: FALHOU". Nothing of the user's files is written.
#include "mocap_engine_scene.h"
#include "mocap_face_capture.h"
#include "face_rig.h"
#include "retarget_face.h"
#include "pose_limits.h"

static bool rgrosto_import(App* app, const char* path) {
    if (strstr(path, ".tlend")) return app_open_path(app, path);
    size_t L = strlen(path);
    if (L > 6 && (strcmp(path + L - 6, ".blend") == 0 || strcmp(path + L - 6, ".BLEND") == 0)) { // File > Import > Blender
        char rep[512] = "";
        return app_import_blend(app, path, NULL, rep, sizeof rep);
    }
    const IoFormat* f = io_format_for_path(path);
    IoImportOptions o;
    if (f) io_format_defaults(f, &o, NULL);
    return f && app_import_format(app, f->id, path, &o, NULL, NULL, 0);
}

// The view on the character's head, from the front and close, the head on the left half (the window is on the right);
// the rig's bones hidden so the face reads
static void rgrosto_face_view(App* app, int arm) {
    Scene* s = &app->scene;
    Armature* a = arm >= 0 ? object_armature(s, &s->objects[arm]) : NULL;
    int hb = a && a->charmap ? charmap_bone(a, a->charmap, CR_HEAD) : -1;
    if (hb < 0) return;
    vec3 h = mat4_mul_point(object_matrix(&s->objects[arm]), v3_scale(v3_add(bone_pose_head(&a->bones[hb]), bone_pose_tail(&a->bones[hb])), 0.5f));
    // the side the face looks to: the head's front (armature -Y at rest) as the pose turns it; facing +Y: the back view
    mat4 W = mat4_mul(object_matrix(&s->objects[arm]), a->bones[hb].pose);
    mat4 R0 = bone_rest_matrix(a->bones[hb].head, a->bones[hb].tail, a->bones[hb].roll);
    mat4 R0i;
    if (!mat4_inverse(R0, &R0i)) R0i = mat4_identity();
    vec3 fwd = mat4_mul_dir(mat4_mul(W, R0i), v3(0, -1, 0));
    bool back = fwd.y > 0.0f;
    view3d_axis_view(&app->view, 1, back);
    app->view.dist = 0.55f;
    app->view.target = v3_add(h, v3(back ? -0.22f : 0.22f, 0, 0)); // the head on the screen's left half
    app->view.show_bones = false; // the bones not drawn (the rig still evaluated), the face reads
    app_evaluate(app);
}

static bool rgrosto_step(App* app, int step) {
    (void)step;
    static int stage = 0, bad = 0, src = -1, first_dst = -1, second = -1;
    static int fala_first = 0, fala_last = 0, fala_i = 0, fala_hide_from = -1; // TLENDER_RG_FALA: the baked speech's pictures
    static double hold_until = 0;
    static const char* shot;
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    RtFace* f = ui_retarget_face(app);
    if (tl_time_seconds() < hold_until) return true;
    if (shot) {
        rgretarget_shot(app, shot);
        shot = NULL;
    }
    const char* project = getenv("TLENDER_RG_SOURCE");
    if (!project || !project[0]) { // no default: the project folder is the user's (<engine folder>\projects\<name>\exmr)
        sm_log("rgrosto: FALHOU (TLENDER_RG_SOURCE vazio: a pasta do projeto do RGB MoCap)");
        stage = 0;
        return false;
    }
    const char* character = getenv("TLENDER_RG_CHAR");
    char character_def[512];
    if (!character || !character[0]) { // default: Woman.fbx in the user's Downloads
        const char* home = getenv("USERPROFILE");
        snprintf(character_def, sizeof character_def, "%s\\Downloads\\Woman.fbx", home ? home : "C:");
        character = character_def;
    }
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        bool ok = rgrosto_import(app, character);
        ui_retarget_window_close(app);
        app_set_workspace(app, WS_ANIMATION);
        sm_back_to_object(app);
        if (!ok) bad++;
        sm_log("rgrosto: personagem %s %s (%d objetos)", character, ok ? "aberto" : "NÃO ABRIU", s->object_count);
        stage = ok ? 1 : 99;
        hold_until = tl_time_seconds() + 0.3;
        return true;
    }
    case 1: {
        // the body of the project as the Mocap tab puts it, and its tracked face
        char err[256] = "";
        MocapRigMotion m;
        memset(&m, 0, sizeof m);
        src = -1;
        if (mocap_rig_motion_load(project, "corrected_initial", &m, err, sizeof err)) {
            MocapRigSceneOptions o;
            memset(&o, 0, sizeof o);
            o.name = "Mocap ExMR";
            o.set_fps = o.set_range = true;
            src = mocap_rig_motion_to_scene(s, &m, &o, err, sizeof err);
            mocap_rig_motion_free(&m);
        }
        if (src >= 0) ui_retarget_window_open(app, src, -1);
        first_dst = j->dst;
        char root[1100];
        MocapFaceCapture fc;
        memset(&fc, 0, sizeof fc);
        FaceAnim fa;
        const char* face_file = getenv("TLENDER_RG_FACE"); // a face file (.txt / Live Link .csv) instead of the project's
        bool face;
        if (face_file && face_file[0]) {
            face = faceanim_load(face_file, &fa, err, sizeof err);
            if (face && fa.count > 0) { // the scene long enough for the whole face (the body holds its last pose)
                int last = s->frame_start + fa.frame[fa.count - 1] + 1;
                if (last > s->frame_end) s->frame_end = last;
            }
            face = face && ui_retarget_face_set_source_anim(app, &fa, face_file);
        } else
            face = mfc_root_for(project, root, sizeof root, err, sizeof err) && mfc_load(root, &fc, err, sizeof err) &&
                   mfc_to_faceanim(&fc, project, true, s->frame_start > 0 ? s->frame_start : 1, &fa, err, sizeof err) &&
                   ui_retarget_face_set_source_anim(app, &fa, TR("Rastreio do rosto da aba Mocap"));
        if (face) faceanim_free(&fa);
        mfc_free(&fc);
        ui_retarget_window_set_tab(1);
        int c[RTF_EXPR_STATE_COUNT];
        rtface_counts(f, s, c);
        bool ok = src >= 0 && rtjob_ready(j, s) && face && f->dst >= 0 && rtface_ready(f, s);
        if (!ok) bad++;
        char sum[256] = "";
        mrt_face_summary(&f->fi, sum, sizeof sum);
        sm_log("rgrosto: origem %d, destino \"%s\"; %s; %d ligadas, %d sugeridas, %d sem alvo; rosto do mocap %d quadros%s%s", src,
               j->dst >= 0 ? s->objects[j->dst].name : "-", sum, c[RTF_EXPR_OK], c[RTF_EXPR_SUGGESTED], c[RTF_EXPR_NONE], f->ns, err[0] ? "; " : "", err);
        { // the target rig's limits: in Local Space (kept by the retarget) and in the other spaces (left to the rig)
            Armature* da = j->dst >= 0 ? object_armature(s, &s->objects[j->dst]) : NULL;
            int loc_rot = 0, other = 0, deform_lim = 0;
            for (int b = 0; da && b < da->bone_count; b++) {
                bool any = false;
                for (int k = 0; k < da->bones[b].con_count; k++) {
                    const BoneConstraint* c = &da->bones[b].cons[k];
                    if (c->type != CON_LIMIT_ROTATION && c->type != CON_LIMIT_LOCATION) continue;
                    any = true;
                    if (c->owner_space != CON_SPACE_LOCAL) other++;
                }
                if (pose_limit_has(da, b)) {
                    loc_rot++, deform_lim += da->bones[b].deform;
                    for (int k = 0; k < da->bones[b].con_count; k++) {
                        const BoneConstraint* c = &da->bones[b].cons[k];
                        if (c->type == CON_LIMIT_ROTATION || c->type == CON_LIMIT_LOCATION)
                            sm_log("rgrosto:   %s: %s X %s[%.3g, %.3g] Y %s[%.3g, %.3g] Z %s[%.3g, %.3g]", da->bones[b].name,
                                   c->type == CON_LIMIT_ROTATION ? "Limit Rotation (graus)" : "Limit Location", c->axis[0] ? "" : "livre ",
                                   c->min[0] * (c->type == CON_LIMIT_ROTATION ? 57.2958f : 1.0f), c->max[0] * (c->type == CON_LIMIT_ROTATION ? 57.2958f : 1.0f),
                                   c->axis[1] ? "" : "livre ", c->min[1] * (c->type == CON_LIMIT_ROTATION ? 57.2958f : 1.0f),
                                   c->max[1] * (c->type == CON_LIMIT_ROTATION ? 57.2958f : 1.0f), c->axis[2] ? "" : "livre ",
                                   c->min[2] * (c->type == CON_LIMIT_ROTATION ? 57.2958f : 1.0f), c->max[2] * (c->type == CON_LIMIT_ROTATION ? 57.2958f : 1.0f));
                    }
                }
                (void)any;
            }
            sm_log("rgrosto: limites do destino: %d ossos com Limit Rotation/Location local (%d deformam), %d limites em outros espaços",
                   loc_rot, deform_lim, other);
        }
        stage = ok ? 21 : 99;
        shot = "rosto_janela";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 21: {
        // "Limpar tudo" of the face and its undo; "Limpar mapa" of the target and Ctrl+Z
        int face0 = f->prof ? f->prof->map_count : 0;
        int cleared = ui_retarget_face_clear(app);
        int face_after = f->prof ? f->prof->map_count : -1;
        bool back = ui_retarget_face_unclear(app);
        int face_back = f->prof ? f->prof->map_count : -1;
        Armature* da = j->dst >= 0 ? object_armature(s, &s->objects[j->dst]) : NULL;
        int roles0 = da && da->charmap ? charmap_mapped_count(da->charmap) : 0;
        int roles_cleared = ui_retarget_window_clear_map(app, 1);
        da = j->dst >= 0 ? object_armature(s, &s->objects[j->dst]) : NULL;
        int roles_after = da && da->charmap ? charmap_mapped_count(da->charmap) : -1;
        bool ready_after = rtjob_ready(j, s);
        app_undo(app);
        da = j->dst >= 0 ? object_armature(s, &s->objects[j->dst]) : NULL;
        int roles_back = da && da->charmap ? charmap_mapped_count(da->charmap) : -1;
        bool ok = face0 > 0 && cleared == face0 && face_after == 0 && back && face_back == face0 && roles0 > 0 && roles_cleared == roles0 &&
                  roles_after == 0 && !ready_after && roles_back == roles0 && rtjob_ready(j, s);
        sm_log("rgrosto: limpar rosto %d -> %d, desfazer -> %d; limpar mapa do destino %d -> %d papéis (pronto %s), Ctrl+Z -> %d (pronto %s)%s",
               face0, face_after, face_back, roles0, roles_after, ready_after ? "sim" : "não", roles_back, rtjob_ready(j, s) ? "sim" : "não",
               ok ? "" : "  FALHOU");
        if (!ok) bad++;
        stage = 2;
        return true;
    }
    case 2: {
        // the face at rest, the view on it
        ui_retarget_preview(app, ui_retarget_preview_target(), false);
        ui_retarget_face_select(face_arkit_find("jawOpen"));
        rgrosto_face_view(app, f->fi.arm);
        stage = 20;
        shot = "rosto_neutro";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 20: {
        // one expression tested on the character
        ui_retarget_face_test(app, 1.0f);
        sm_log("rgrosto: testar jawOpen em 1 (o resto em 0)");
        stage = 3;
        shot = "rosto_testar_boca";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 3: {
        ui_retarget_face_test(app, 0.0f);
        ui_retarget_face_select(face_arkit_find("eyeBlinkLeft"));
        ui_retarget_face_test(app, 1.0f);
        stage = 4;
        shot = "rosto_testar_piscar";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 4: {
        // a link by hand: mouthSmileLeft also onto a bone, then confirmed; the suggestions of the mouth confirmed
        ui_retarget_face_test(app, 0.0f);
        int e = face_arkit_find("mouthSmileLeft");
        ui_retarget_face_select(e);
        Armature* a = f->fi.arm >= 0 ? object_armature(s, &s->objects[f->fi.arm]) : NULL;
        const char* bone = a && armature_find_bone(a, "c_lips_smile.l") >= 0 ? "c_lips_smile.l" : f->fi.jaw_bone;
        int got = ui_retarget_face_add_bone(app, bone, MRT_FT_BONE_ROT, 1, 8.0f);
        for (int x = 0; x < FACE_ARKIT_COUNT; x++)
            if (rtface_expr_group(x) == RTF_G_MOUTH || rtface_expr_group(x) == RTF_G_JAW) rtface_confirm_expr(f, x);
        ui_retarget_face_test(app, 1.0f);
        int c[RTF_EXPR_STATE_COUNT];
        rtface_counts(f, s, c);
        if (got < 0) bad++;
        sm_log("rgrosto: ligação à mão mouthSmileLeft > %s (rot. Y 8°): %s; agora %d ligadas, %d sugeridas", bone, got >= 0 ? "ok" : "FALHOU", c[RTF_EXPR_OK],
               c[RTF_EXPR_SUGGESTED]);
        stage = 5;
        shot = "rosto_ligacao_a_mao";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 5: {
        ui_retarget_face_test(app, 0.0f);
        bool ok = ui_retarget_profile_save(app, "Meu Rig");
        if (!ok) bad++;
        sm_log("rgrosto: salvar perfil \"Meu Rig\": %s", ok ? "ok" : "FALHOU");
        stage = 6;
        hold_until = tl_time_seconds() + 0.3;
        return true;
    }
    case 6: {
        // the same rig again as another character: chosen as the target, the profile applies by itself
        int before = s->object_count;
        fala_hide_from = before;
        bool ok = rgrosto_import(app, character);
        second = -1;
        for (int i = before; ok && i < s->object_count && second < 0; i++)
            if (object_armature(s, &s->objects[i]) && rtjob_suggest_target(s, src) >= 0) {
                // the imported armature with the skinned mesh (as the window would guess it among the new ones)
                for (int k = before; k < s->object_count; k++)
                    if (s->objects[k].type == OBJ_MESH && s->objects[k].deform_armature == i) second = i;
            }
        if (second >= 0) {
            Object* o = &s->objects[second];
            o->loc = v3_add(o->loc, v3(1.2f, 0, 0)); // beside the first
            app_evaluate(app);
            ui_retarget_choose_target(app, second);
        }
        const char* applied = ui_retarget_profile_applied();
        bool hit = second >= 0 && j->dst >= 0 && strcmp(applied, "Meu Rig") == 0;
        int c[RTF_EXPR_STATE_COUNT];
        rtface_counts(f, s, c);
        if (!hit) bad++;
        sm_log("rgrosto: segundo personagem \"%s\" no mesmo rig: perfil aplicado sozinho: \"%s\" %s; status \"%s\"; rosto %d ligadas, %d sugeridas",
               second >= 0 ? s->objects[second].name : "-", applied, hit ? "ok" : "FALHOU", app->status, c[RTF_EXPR_OK], c[RTF_EXPR_SUGGESTED]);
        ui_retarget_window_set_tab(1);
        rgrosto_face_view(app, j->dst);
        stage = 7;
        shot = "rosto_perfil_aplicado";
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 7: {
        for (int i = 0; i < s->object_count; i++) // the rigs shown again for the bake
            if (object_armature(s, &s->objects[i])) s->objects[i].hide = false;
        RetargetReport rep;
        memset(&rep, 0, sizeof rep);
        if (getenv("TLENDER_RG_FACE") && src >= 0) { // a face file alone: the body source at rest, only the face moves
            for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) s->objects[src].layer_action[l] = -1;
            Armature* sa = object_armature(s, &s->objects[src]);
            for (int b = 0; sa && b < sa->bone_count; b++) sa->bones[b].loc = v3(0, 0, 0), quat_identity(sa->bones[b].quat);
            if (sa) armature_update(sa);
            if (j->frame_end < s->frame_end) j->frame_end = s->frame_end; // the whole face file
            app_evaluate(app);
        }
        int frames = ui_retarget_window_bake(app, &rep);
        const RtfBakeReport* fr = rtjob_last_face_bake();
        bool ok = frames > 0 && fr->frames > 0 && fr->keys > 0;
        if (!ok) bad++;
        sm_log("rgrosto: assado com o rosto: %d quadros, %d ossos; rosto %d quadros, %d keys; limites do rig: até %d ossos cortados, em %d quadros; status \"%s\"",
               frames, rep.bones_keyed, fr->frames, fr->keys, rep.limited_bones, rep.limited_frames, app->status);
        fala_first = fr->first, fala_last = fr->last;
        app_set_frame(app, (fr->first + fr->last) / 2);
        app_evaluate(app);
        rgrosto_face_view(app, j->dst);
        ui_retarget_window_set_tab(0);
        stage = getenv("TLENDER_RG_FALA") ? 40 : 8;
        shot = "rosto_assado";
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 40: {
        // TLENDER_RG_FALA=<n>: the baked face played back, n frames with the whole face in view (the window closed),
        // the jaw's and a lid's angle logged on each (rgretarget_fala_NN.png)
        // TLENDER_RG_FALA_QUADROS="283,350,473": those frames instead; TLENDER_RG_SHADE=texture|albedo: the view's
        // shading (Solid with the Texture color, or the Real-Time engine's Albedo view)
        static int pick[64], npick = -1;
        if (npick < 0) {
            npick = 0;
            const char* q = getenv("TLENDER_RG_FALA_QUADROS");
            for (const char* c = q; c && *c && npick < 64;) {
                pick[npick++] = atoi(c);
                c = strchr(c, ',');
                if (c) c++;
            }
        }
        int n = npick > 0 ? npick : atoi(getenv("TLENDER_RG_FALA"));
        if (n < 1) n = 1;
        if (n > 60) n = 60;
        if (fala_i == 0) {
            ui_retarget_window_close(app);
            (void)fala_hide_from;
            for (int i = 0; i < s->object_count; i++) { // the other characters out of the way: what another armature owns
                const Object* ob = &s->objects[i];
                int owner = ob->type == OBJ_ARMATURE ? i : (ob->deform_modifier && ob->deform_armature >= 0 ? ob->deform_armature : -1);
                for (int p = ob->parent, d = 0; owner < 0 && p >= 0 && d < 64; p = s->objects[p].parent, d++)
                    if (s->objects[p].type == OBJ_ARMATURE) owner = p;
                if (owner >= 0 && owner != j->dst) s->objects[i].hide = true;
                else if (owner == j->dst) s->objects[i].hide = false;
            }
            const char* sh = getenv("TLENDER_RG_SHADE");
            if (sh && strcmp(sh, "texture") == 0) app->view.shading = VP_SOLID, app->view.solid_color = SOLID_COLOR_TEXTURE;
            else if (sh && strcmp(sh, "albedo") == 0) {
                app->view.shading = VP_RENDERED, app->view.shade.rt_view = RT_VIEW_ALBEDO;
                s->render.engine = RENDER_ENGINE_REALTIME;
            }
        }
        if (fala_i >= n) {
            stage = 8;
            return true;
        }
        int fr = npick > 0 ? pick[fala_i] : fala_first + (int)((double)(fala_last - fala_first) * fala_i / (n > 1 ? n - 1 : 1) + 0.5);
        app_set_frame(app, fr);
        app_evaluate(app);
        int arm = f->fi.arm >= 0 ? f->fi.arm : j->dst;
        Armature* a = arm >= 0 ? object_armature(s, &s->objects[arm]) : NULL;
        int hb = a && f->fi.head_bone[0] ? armature_find_bone(a, f->fi.head_bone) : -1;
        if (hb >= 0) {
            mat4 M = object_matrix(&s->objects[arm]); // the head in the world (a rig's object may be scaled or turned)
            vec3 wh = mat4_mul_point(M, bone_pose_head(&a->bones[hb])), wt = mat4_mul_point(M, bone_pose_tail(&a->bones[hb]));
            float hl = fmaxf(v3_len(v3_sub(wt, wh)), 1e-3f);
            vec3 h = v3_scale(v3_add(wh, wt), 0.5f);
            sm_log("rgrosto: cabeça %s em (%.2f %.2f %.2f), %.3f de comprimento", a->bones[hb].name, h.x, h.y, h.z, hl);
            bool top = getenv("TLENDER_RG_VIEW") && strcmp(getenv("TLENDER_RG_VIEW"), "top") == 0; // from above, the eyes' bones
            view3d_axis_view(&app->view, top ? 7 : 1, false);
            app->view.dist = top ? 1.0f * hl : 1.9f * hl;
            app->view.target = top ? h : v3_add(h, v3(0, 0, -0.3f * hl)); // down to the jaw
            app->view.show_bones = top;
            app_evaluate(app);
        }
        float ang[2] = { 0, 0 };
        const char* bn[2] = { f->fi.jaw_bone, f->fi.lid_bone[0][0] };
        for (int k = 0; k < 2 && a; k++) {
            int b = bn[k][0] ? armature_find_bone(a, bn[k]) : -1;
            if (b < 0) continue;
            float w = fminf(fabsf(a->bones[b].quat[0]), 1.0f); // its own turn (from its rest, in its parent)
            ang[k] = TL_RAD2DEG(2.0f * acosf(w));
        }
        float look[2][2] = { { 0, 0 }, { 0, 0 } }; // each eye: where its bone points (armature: + to the character's left, + up)
        for (int e = 0; e < 2 && a; e++) {
            int b = f->fi.eye_bone[e][0] ? armature_find_bone(a, f->fi.eye_bone[e]) : -1;
            if (b < 0) continue;
            vec3 d = v3_sub(bone_pose_tail(&a->bones[b]), bone_pose_head(&a->bones[b])), r = v3_sub(a->bones[b].tail, a->bones[b].head);
            look[e][0] = TL_RAD2DEG(atan2f(d.x, -d.y) - atan2f(r.x, -r.y));
            look[e][1] = TL_RAD2DEG(atan2f(d.z, sqrtf(d.x * d.x + d.y * d.y)) - atan2f(r.z, sqrtf(r.x * r.x + r.y * r.y)));
        }
        sm_log("rgrosto: fala %d/%d quadro %d: mandíbula %.1f°, pálpebra de cima (E) %.1f°, olho E %+.1f° lado %+.1f° cima, olho D %+.1f° lado %+.1f° cima",
               fala_i + 1, n, fr, ang[0], ang[1], look[0][0], look[0][1], look[1][0], look[1][1]);
        static char name[32];
        snprintf(name, sizeof name, "fala_%02d", fala_i + 1);
        shot = name;
        fala_i++;
        hold_until = tl_time_seconds() + (getenv("TLENDER_RG_SHADE") && strcmp(getenv("TLENDER_RG_SHADE"), "albedo") == 0 ? 2.5 : 0.4);
        return true;
    }
    case 8: {
        // the phone's layout (one column) of the Face part
        ui_retarget_window_close(app);
        for (int i = 0; i < TL_MAX_FLOATS; i++) // the floating Retarget editor closed: the phone's own window instead
            if (app->floats[i].used && app->floats[i].editor == ED_RETARGET) app->floats[i].used = false;
        ui_retarget_window_force_phone(true);
        ui_retarget_window_open(app, src, j->dst);
        ui_retarget_window_set_tab(1);
        ui_retarget_face_select(face_arkit_find("jawOpen"));
        stage = 9;
        shot = "rosto_celular";
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    default:
        ui_retarget_window_force_phone(false);
        ui_retarget_window_close(app);
        (void)first_dst;
        sm_log(bad ? "rgrosto: FALHOU (%d coisa(s) fora do esperado)" : "rgrosto: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
}
