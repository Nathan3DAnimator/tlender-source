// TLENDER_SMOKE=anvisual (AN-D, the animator's visualization and physics help) in the running program: a cube that
// jumps (keys on Z at 1, 13 and 25), then through the functions the mouse and the buttons call:
// - a pencil stroke over the view is one undo step and is drawn; undo takes it away, redo brings it back;
// - the ghosts only on keyed frames show the cube's deformed mesh at its neighboring keys, in the chosen colors;
// - the arc tracker follows a vertex of the cube (a point per frame drawn);
// - the spacing chart shows the segment after a selected key;
// - the physics help finds the jump and "Corrigir trajetória" makes the center of mass follow the parabola, one undo
//   step;
// the switches go back to what they were.
#include "anim_visual.h"
#include "drawover.h"
#include "ui_anim_visual.h"

static bool anvisual_step(App* app, int step) {
    static int bad, base_pos, cube, frame0, fs0, fe0;
    static bool onion0, keys0, mesh0;
    Scene* s = &app->scene;
    View3D* v = &app->view;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        frame0 = s->frame_current, fs0 = s->frame_start, fe0 = s->frame_end;
        onion0 = app->onion_on, keys0 = app->onion_keys, mesh0 = app->onion_mesh;
        ui_op_run(app, "object.add type=cube name=AnVisual", 'm');
        cube = s->object_count - 1;
        app_set_object_selection(app, cube, false);
        const float fr[3] = { 1, 13, 25 }, z[3] = { 1, 2.2f, 1 };
        for (int i = 0; i < 3; i++) {
            s->objects[cube].loc = v3(0, 0, z[i]);
            anim_key_object(s, cube, fr[i], KEY_LOC, 0, 0);
        }
        s->frame_start = 1, s->frame_end = 30;
        app_set_frame(app, 7);
        app_anim_changed(app);
        undo_push(app, "anvisual: cubo que pula");
        // a pencil stroke across the middle of the view
        const float red[4] = { 1, 0.2f, 0.2f, 1 };
        ui_av_draw_set(AV_PENCIL, red, 5.0f, 1, 0);
        ui_av_draw_arm(app, true);
        int pos = app->undo_pos;
        float cx = v->x + v->w * 0.5f, cy = v->y + v->h * 0.5f;
        bool began = ui_av_draw_begin(app, cx - 80, cy);
        for (int k = 1; began && k <= 16; k++) ui_av_draw_update(app, cx - 80 + 10.0f * (float)k, cy + 20.0f * sinf((float)k * 0.5f));
        ui_av_draw_end(app, true);
        int strokes = s->drawover ? s->drawover->stroke_count : 0;
        bool ok = began && strokes == 1 && app->undo_pos == pos + 1 && s->drawover->keys[0].frame == 7;
        if (!ok) bad++;
        sm_log("anvisual: um traço de lápis no quadro 7 (%d traço(s), passo de desfazer %s)%s", strokes, app->undo_pos == pos + 1 ? "sim" : "NÃO",
               ok ? "" : "  ERRADO");
        // the ghosts: the cube's mesh at its neighboring keys
        app->onion_on = app->onion_keys = app->onion_mesh = true;
        // the arc tracker on vertex 0 of the cube, the physics help on
        ui_av_arc_set(app, true, cube, 0);
        *ui_av_physics_on() = true;
        return true;
    }
    if (step == 1 || step == 2) return true;
    if (step == 3) {
        int drawn = ui_av_draw_strokes_drawn();
        int ghosts = 0, tris = 0;
        ui_mesh_ghost_stats(&ghosts, &tris);
        int arc = ui_av_arc_points();
        bool ok = drawn >= 1 && ghosts == 3 && tris > 0 && arc == 30;
        if (!ok) bad++;
        sm_log("anvisual: desenhado %d traço(s); fantasmas da malha nas keys vizinhas: %d (esperado 3: quadros 1, 13 e 25), %d triângulos; arco com %d "
               "pontos (esperado 30)%s",
               drawn, ghosts, tris, arc, ok ? "" : "  ERRADO");
        // undo / redo of the stroke
        app_undo(app);
        int after_undo = s->drawover ? s->drawover->stroke_count : 0;
        app_redo(app);
        int after_redo = s->drawover ? s->drawover->stroke_count : 0;
        ok = after_undo == 0 && after_redo == 1;
        if (!ok) bad++;
        sm_log("anvisual: desfazer tira o traço (%d), refazer devolve (%d)%s", after_undo, after_redo, ok ? "" : "  ERRADO");
        // the spacing chart: the key of frame 1 selected
        AnimFilter f = { false, 0, true, cube };
        anim_keys_select_all(s, &f, 1);
        anim_keys_select_at(s, &f, 1.0f, false);
        *ui_av_spacing_open() = true;
        return true;
    }
    if (step == 4) return true;
    if (step == 5) { // TLENDER_SMOKE_HOLD=<frames>: everything stays on screen first (a screenshot)
        static int hold = -1;
        if (hold < 0) {
            const char* e = getenv("TLENDER_SMOKE_HOLD");
            hold = e ? atoi(e) / 9 : 0;
        }
        if (hold > 0) {
            hold--;
            g_sm.step--;
        }
        return true;
    }
    if (step == 6) {
        int rows = ui_av_spacing_rows();
        bool ok = rows >= 1;
        if (!ok) bad++;
        sm_log("anvisual: gráfico de espaçamento com %d linha(s) (a key do quadro 1 de Z)%s", rows, ok ? "" : "  ERRADO");
        *ui_av_spacing_open() = false;
        ui_av_draw_arm(app, false);
        // the physics: one jump, 1 to 25; the fix as one undo step, after it the center of mass on the parabola
        int jumps[8];
        int nj = ui_av_physics_jumps(app, jumps, 4);
        int pos = app->undo_pos;
        int keyed = nj == 1 ? ui_av_physics_fix(app, jumps[0], jumps[1]) : 0;
        // the Bezier keys leave the cube within the contact tolerance a frame after 1 and before 25: the jump is about 2-24
        int a = nj == 1 ? jumps[0] : 0, b = nj == 1 ? jumps[1] : 0, len = b - a;
        PhysSample smp[32];
        bool sampled = nj == 1 && len > 1 && len < 32 && phys_sample_range(s, cube, a, b, -1, smp);
        float worst = 0.0f, fps = s->fps > 0.0f ? s->fps : 24.0f;
        for (int k = 0; sampled && k <= len; k++)
            worst = fmaxf(worst, v3_len(v3_sub(smp[k].com, phys_ballistic(smp[0].com, smp[len].com, (float)len / fps, phys_gravity(s), (float)k / fps))));
        ok = nj == 1 && a >= 1 && a <= 3 && b >= 23 && b <= 25 && keyed == len - 1 && app->undo_pos == pos + 1 && sampled && worst < 2e-3f;
        if (!ok) bad++;
        sm_log("anvisual: física: %d salto(s) (%d-%d), corrigir pôs key em %d quadros num passo de desfazer, o centro de massa fica a %.4f m da "
               "parábola%s",
               nj, nj ? jumps[0] : -1, nj ? jumps[1] : -1, keyed, worst, ok ? "" : "  ERRADO");
        return true;
    }
    *ui_av_physics_on() = false;
    ui_av_arc_set(app, false, -1, -1);
    app->onion_on = onion0, app->onion_keys = keys0, app->onion_mesh = mesh0;
    app_undo_goto(app, base_pos);
    s->frame_start = fs0, s->frame_end = fe0;
    app_set_frame(app, frame0);
    sm_log(bad ? "anvisual: FALHOU (%d coisa(s) fora do esperado)" : "anvisual: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
