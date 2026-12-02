// TLENDER_SMOKE=rgmocap4 (RG4, PC): the Mocap tab's contacts timeline, face and export in the running program, used as a
// user does: a mesh with ARKit shape keys in the scene (it takes the face), the tab opened, a video opened
// (TLENDER_MOCAP_VIDEOS, the first; TLENDER_MOCAP_END the trim's end, 4 by default), "Rastrear rosto" checked, Reconstruct 3D
// (the AI stages come from the cache when the same take was made before), then: the contact tracks shown, a lock cut in
// half and saved, Apply Correction, the face tracked after the motion and keyed on the mesh, Set Neutral, File > Export
// (FBX with the face beside it, and BVH) to %TEMP%/tlender_rg4_smoke, and the contacts back to automatic + Apply
// Correction (the project as it was). Pictures as in the rgmocap smoke (TLENDER_SMOKE_SHOT_DIR, rgmocap4_<n>.png).
// Ends "rgmocap4: OK" or "rgmocap4: FALHOU".
#include "mocap_contacts.h"
#include "mocap_export.h"
#include "ui_mocap_rg4.h"

static void rg4s_shot(App* app, const char* name) {
    char n[96];
    snprintf(n, sizeof n, "4_%s", name); // rgmocap_shot writes rgmocap_<name>.png: rgmocap_4_<name>.png
    rgmocap_shot(app, n);
}

static bool rg4s_fail(const char* why) {
    sm_log("rgmocap4: %s", why);
    sm_log("rgmocap4: FALHOU");
    return false;
}

static bool rgmocap4_step(App* app, int step) {
    (void)step;
    static int stage = 0, mesh = -1;
    static double hold_until = 0, hold_s = -1, t0 = 0;
    static char last_stage[64], fbx[1100], bvh[1100];
    static McRange before, after;
    static int track = 0;
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    if (tl_time_seconds() < hold_until) return true;
    MocapSession* ms = ui_mocap_engine_session();
    MocapContacts* c = ui_mocap_rg4_contacts();
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        // the face mesh: a cube with ARKit keys
        Scene* s = &app->scene;
        mesh = scene_add_primitive(s, PRIM_CUBE, v3(1.5f, 0, 1));
        if (mesh >= 0) {
            snprintf(s->objects[mesh].name, sizeof s->objects[mesh].name, "Rosto ARKit");
            Mesh* m = &s->meshes[s->objects[mesh].mesh];
            shapekey_add(m, "Basis", false);
            static const char* const keys[] = { "jawOpen", "eyeBlinkLeft", "eyeBlinkRight", "mouthSmileLeft", "mouthSmileRight", "browInnerUp" };
            for (int i = 0; i < 6; i++) shapekey_add(m, keys[i], false);
        }
        app_set_workspace(app, WS_MOCAP);
        sm_log("rgmocap4: aba Mocap aberta; malha do rosto %d", mesh);
        stage++;
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 1: {
        if (!ms->engine_ok) return rg4s_fail(ms->status);
        const char* vids = getenv("TLENDER_MOCAP_VIDEOS");
        char path[1024] = "";
        if (vids) {
            snprintf(path, sizeof path, "%s", vids);
            char* semi = strchr(path, ';');
            if (semi) *semi = 0;
        }
        if (!path[0]) return rg4s_fail("sem TLENDER_MOCAP_VIDEOS");
        ui_mocap_engine_open_video(app, path);
        const char* e = getenv("TLENDER_MOCAP_END");
        ui_mocap_engine_set_trim(0, e ? (float)atof(e) : 4.0f);
        ui_mocap_rg4_set_face(app, true, true, mesh);
        rg4s_shot(app, "1_video");
        if (!ui_mocap_engine_reconstruct()) return rg4s_fail(ms->status);
        t0 = tl_time_seconds();
        sm_log("rgmocap4: Reconstruir 3D com Rastrear rosto marcado");
        stage++;
        return true;
    }
    case 2: // the reconstruction, then the face after it (queue_face_after_reconstruction)
        if (strcmp(last_stage, ms->stage)) {
            snprintf(last_stage, sizeof last_stage, "%s", ms->stage);
            sm_log("rgmocap4: etapa %s (%.0f s)", last_stage, tl_time_seconds() - t0);
        }
        if (tl_time_seconds() - t0 > 3600) return rg4s_fail("passou de uma hora");
        if (ms_busy(ms)) return true;
        if (ms->state != MS_DONE) return rg4s_fail(ms->status);
        if (ui_mocap_engine_object() < 0 || !c->available) return true; // the tick puts the result in and reads the contacts
        sm_log("rgmocap4: na cena; contatos: %d quadros, pé E %d, pé D %d, mão E %d, mão D %d travas", c->frames, c->ranges[0].n, c->ranges[1].n,
               c->ranges[2].n, c->ranges[3].n);
        rg4s_shot(app, "2_contatos");
        stage++;
        return true;
    case 3: { // the face tracked after the motion and keyed onto the mesh
        if (ui_mocap_rg4_busy()) {
            if (tl_time_seconds() - t0 > 3600) return rg4s_fail("o rosto não terminou");
            return true;
        }
        int tracked = 0, frames = ui_mocap_rg4_face_frames(&tracked);
        sm_log("rgmocap4: rosto em %d de %d quadros", tracked, frames);
        if (!frames || !tracked) return rg4s_fail("o rosto não foi rastreado");
        Scene* s = &app->scene;
        const Mesh* m = &s->meshes[s->objects[mesh].mesh];
        float lo = 1, hi = 0;
        for (int f = s->frame_start; f <= s->frame_end; f += 2) {
            anim_evaluate_scene(s, (float)f);
            int k = shapekey_find(m, "jawOpen");
            float v = k > 0 ? m->sk->keys[k].value : 0;
            lo = fminf(lo, v), hi = fmaxf(hi, v);
        }
        sm_log("rgmocap4: jawOpen na malha %.3f..%.3f", lo, hi);
        if (!(hi > lo)) return rg4s_fail("a malha não recebeu o rosto");
        app_set_frame(app, s->frame_start + (s->frame_end - s->frame_start) / 2);
        scene_select_only(s, mesh);
        rg4s_shot(app, "3_rosto");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    }
    case 4: { // a lock cut in half, saved, Apply Correction
        track = c->ranges[1].n ? 1 : 0;
        if (!c->ranges[track].n) return rg4s_fail("sem travas para editar");
        before = c->ranges[track].r[0], after = before;
        after.end = before.end - (before.end - before.start) / 2;
        if (!mct_change(c, track, 0, &before, &after) || !ui_mocap_rg4_save_contacts(app)) return rg4s_fail("não deu para editar o contato");
        sm_log("rgmocap4: trava %d..%d -> %d..%d (revisão %s)", before.start, before.end, after.start, after.end, c->revision);
        app_set_frame(app, app->scene.frame_start + after.end);
        rg4s_shot(app, "4_editado");
        if (!ms_apply_correction(ms)) return rg4s_fail(ms->status);
        t0 = tl_time_seconds();
        stage++;
        return true;
    }
    case 5:
        if (ms_busy(ms)) return true;
        if (ms->state != MS_DONE) return rg4s_fail(ms->status);
        if (!c->available || !c->manual) return true; // reread after the new result
        if (c->ranges[track].r[0].start != after.start || c->ranges[track].r[0].end != after.end) return rg4s_fail("a correção não manteve a edição");
        sm_log("rgmocap4: Aplicar correção com a edição em %.0f s", tl_time_seconds() - t0);
        rg4s_shot(app, "5_corrigido");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    case 6: { // File > Export: FBX with the face beside
        const char* tmp = getenv("TEMP");
        char dir[1000];
        snprintf(dir, sizeof dir, "%s/tlender_rg4_smoke", tmp ? tmp : ".");
        tl_make_dirs(dir);
        snprintf(fbx, sizeof fbx, "%s/todos.fbx", dir);
        snprintf(bvh, sizeof bvh, "%s/todos.bvh", dir);
        tl_remove_file(fbx), tl_remove_file(bvh);
        MocapExportOptions o;
        mex_defaults(&o);
        o.export_face = o.smooth_face = true;
        if (!ui_mocap_rg4_export(app, ms, &o, fbx)) return rg4s_fail(ui_mocap_rg4_status());
        stage++;
        return true;
    }
    case 7:
    case 8: {
        if (ui_mocap_rg4_busy()) return true;
        const char* want = stage == 7 ? fbx : bvh;
        int64_t sz = 0, mt;
        if (strcmp(ui_mocap_rg4_last_export(), want) || !tl_file_info(want, &sz, &mt)) return rg4s_fail(ui_mocap_rg4_status());
        sm_log("rgmocap4: exportado %s (%lld bytes)", want, (long long)sz);
        if (stage == 7) {
            MocapExportOptions o;
            mex_defaults(&o);
            o.bvh = true;
            if (!ui_mocap_rg4_export(app, ms, &o, bvh)) return rg4s_fail(ui_mocap_rg4_status());
            rg4s_shot(app, "6_exportado");
        }
        stage++;
        return true;
    }
    case 9: // the contacts back to automatic, corrected again: the project as it was
        mct_save(c, false, last_stage, sizeof last_stage);
        if (!ms_apply_correction(ms)) return rg4s_fail(ms->status);
        stage++;
        return true;
    case 10:
        if (ms_busy(ms)) return true;
        if (ms->state != MS_DONE) return rg4s_fail(ms->status);
        sm_log("rgmocap4: contatos de volta ao automático");
        sm_log("rgmocap4: OK");
        stage++;
        return false;
    default: return false;
    }
}
