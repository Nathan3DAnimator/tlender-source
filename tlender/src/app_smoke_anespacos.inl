// TLENDER_SMOKE=anespacos (AN-C: anim_space.h, app_animspace.c, the Animation Timeline's Space group) in the running
// program: a small rig walks (its root moves); in Pose Mode with the foot active, a floating Animation Timeline draws its
// toolbar (with the Space group); the foot switches to the World over the playback range (one undo step, the world pose
// the same on every frame), the sticky's preview gives its trail and the sticky holds the foot over 10..20, a keying
// group made from the foot and the root keys the root when the foot is keyed (I), the world transform is copied and
// pasted, the temporary space goes and comes back, and undo takes everything away. Ends "anespacos: OK" or
// "anespacos: FALHOU".
#include "anim_space.h"
#include "app_animtl.h"

static float anes_worst(App* app, int arm, int foot, const mat4* want, int first, int last) {
    float worst = 0.0f;
    for (int f = first; f <= last; f++) {
        app_set_frame(app, f);
        mat4 w = as_control_world(&app->scene, arm, foot);
        for (int k = 0; k < 16; k++) worst = fmaxf(worst, fabsf(w.m[k] - want[f - first].m[k]));
    }
    return worst;
}

static bool anespacos_step(App* app, int step) {
    static int bad, base_pos, arm, foot, flt;
    static AnimSpaceSettings saved;
    static mat4 want[41];
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        flt = -1;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        saved = *app_animspace_settings();
        s->frame_start = 1;
        s->frame_end = 41;
        s->use_preview = false;
        app_set_frame(app, 1);
        arm = scene_add_armature(s, v3(3, 0, 0));
        Armature* a = object_armature(s, &s->objects[arm]);
        foot = armature_add_bone(a, "foot.L", v3(0.2f, 0, 0.1f), v3(0.2f, -0.3f, 0.1f));
        a->bones[foot].parent = 0;
        armature_update(a);
        for (int f = 1; f <= 41; f += 20) {
            a = object_armature(s, &s->objects[arm]);
            a->bones[0].loc = v3(0, (float)f * 0.05f, 0);
            anim_key_bone(s, arm, 0, (float)f, KEY_LOC, 0, 0);
        }
        for (int f = 1; f <= 41; f += 10) {
            a = object_armature(s, &s->objects[arm]);
            a->bones[foot].loc = v3(0.0f, 0.0f, (f / 10) % 2 ? 0.2f : 0.0f);
            anim_key_bone(s, arm, foot, (float)f, KEY_LOC, 0, 0);
        }
        app_set_object_selection(app, arm, false);
        app_set_mode(app, MODE_POSE);
        a = object_armature(s, &s->objects[arm]);
        for (int b = 0; b < a->bone_count; b++) a->bones[b].select = b == foot;
        a->active = foot;
        undo_push(app, "anespacos: rig");
        float r[4] = { 60, 380, 1500, 230 };
        flt = app_float_open(app, ED_ANIM_TIMELINE, NULL, r);
        bool ok = app->mode == MODE_POSE && flt >= 0;
        if (!ok) bad++;
        sm_log("anespacos: rig %d no Modo Pose com o pé ativo, Animation Timeline flutuante %d%s", arm, flt, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 4) return true; // the toolbar draws (with the Space group)
    if (step == 4) {
        AnimSpaceSettings* st = app_animspace_settings();
        st->range = AS_RANGE_PLAYBACK;
        st->frames = AS_FRAMES_EVERY;
        st->ease_in = st->ease_out = 3;
        st->sticky_rotation = true;
        st->copy_range = false;
        st->temp_in_selected = false;
        for (int f = 1; f <= 41; f++) {
            app_set_frame(app, f);
            want[f - 1] = as_control_world(s, arm, foot);
        }
        // Space switch to the world: one undo step, the world pose kept
        AsSpace list[16];
        int n = as_space_list(s, arm, foot, list, 16), iw = -1;
        for (int i = 0; i < n; i++)
            if (list[i].kind == AS_SPACE_WORLD) iw = i;
        int u0 = app->undo_pos;
        if (iw >= 0) app_animspace_switch(app, &list[iw]);
        float worst = anes_worst(app, arm, foot, want, 1, 41);
        bool ok = iw >= 0 && app->undo_pos == u0 + 1 && worst < 1e-4f;
        if (!ok) bad++;
        sm_log("anespacos: pé no Mundo em 1..41 (um passo de desfazer: %d -> %d), desvio no mundo %.2e%s", u0, app->undo_pos, worst,
               ok ? "" : "  ERRADO");
        // Sticky with its preview
        st->range = AS_RANGE_CUSTOM;
        st->start = 10;
        st->end = 20;
        app_set_frame(app, 10);
        app_animspace_preview(app, AS_PREVIEW_STICKY);
        int np = 0, tool = 0;
        const vec3* pts = app_animspace_preview_points(&np, &tool);
        float spread = 0.0f;
        for (int i = 3; pts && i < 14 && i < np; i++) spread = fmaxf(spread, v3_len(v3_sub(pts[i], pts[3])));
        ok = pts && np == 17 && tool == AS_PREVIEW_STICKY && spread < 1e-5f;
        if (!ok) bad++;
        sm_log("anespacos: prévia do sticky com %d pontos, parados em 10..20 (%.2e)%s", np, spread, ok ? "" : "  ERRADO");
        app_set_frame(app, 10);
        mat4 hold = as_control_world(s, arm, foot);
        app_animspace_sticky(app);
        float drift = 0.0f;
        for (int f = 10; f <= 20; f++) {
            app_set_frame(app, f);
            mat4 w = as_control_world(s, arm, foot);
            for (int k = 12; k < 15; k++) drift = fmaxf(drift, fabsf(w.m[k] - hold.m[k]));
        }
        ok = drift < 1e-4f;
        if (!ok) bad++;
        sm_log("anespacos: sticky segura o pé em 10..20 enquanto a raiz anda (%.2e)%s", drift, ok ? "" : "  ERRADO");
        // Keying group: foot + root; I on the foot keys the root
        Armature* a = object_armature(s, &s->objects[arm]);
        a->bones[0].select = true;
        int g = app_keying_group_new(app, "Pé e raiz");
        a = object_armature(s, &s->objects[arm]);
        a->bones[0].select = false;
        app_set_frame(app, 33);
        app_insert_keyframe(app);
        Action* act = anim_object_action(s, arm, 0, false);
        FCurve* rc = act ? action_find_curve(act, a->bones[0].name, CH_LOC_Y, NULL) : NULL;
        ok = g >= 0 && rc && fcurve_find_key(rc, 33.0f) >= 0;
        if (!ok) bad++;
        sm_log("anespacos: grupo de keys %d; I no pé pôs key na raiz no quadro 33%s", g, ok ? "" : "  ERRADO");
        // Copy and paste in the world (one frame), temporary space there and back
        app_set_frame(app, 5);
        app_animspace_copy(app);
        st->range = AS_RANGE_FRAME;
        app_set_frame(app, 30);
        app_animspace_paste(app, false);
        mat4 w30 = as_control_world(s, arm, foot);
        float pe = 0.0f;
        for (int k = 12; k < 15; k++) pe = fmaxf(pe, fabsf(w30.m[k] - app_animspace_clip()->m[0].m[k]));
        st->range = AS_RANGE_PLAYBACK;
        int objs = s->object_count;
        app_animspace_temp(app);
        bool there = app_animspace_temp_on(app) && s->object_count == objs + 1;
        app_animspace_temp(app);
        bool back = !app_animspace_temp_on(app) && s->object_count == objs;
        ok = pe < 1e-4f && there && back;
        if (!ok) bad++;
        sm_log("anespacos: colar no mundo no 30 (%.2e), espaço temporário ida %d e volta %d%s", pe, there, back, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 8) return true; // the toolbar draws again (a keying group, a clipboard)
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    *app_animspace_settings() = saved;
    app_set_mode(app, MODE_OBJECT);
    app_undo_goto(app, base_pos);
    app_set_frame(app, 1);
    bool gone = s->object_count <= arm;
    if (!gone) bad++;
    sm_log("anespacos: desfazer tira o rig e as keys%s", gone ? "" : "  ERRADO");
    sm_log(bad ? "anespacos: FALHOU (%d coisa(s) fora do esperado)" : "anespacos: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
