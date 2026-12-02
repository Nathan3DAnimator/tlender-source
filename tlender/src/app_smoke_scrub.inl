// TLENDER_SMOKE=scrub (subchat "desempenho da viewport", 12/11/2026): dragging the timeline with mouse events inside
// the program, on the scene opened with it or, without one that has animated modifier stacks, on a scene it makes: a
// sphere with Armature + Subdivision (a modifier stack on the CPU), a cube parented to the animated bone (a "hat") and
// two linked duplicates with a Mirror about an empty (a shared mesh with stacks whose results differ).
// Checks:
// - each scrub step reaches the frame under the mouse and, when the frame is drawn, every modifier stack already is at
//   that frame (the scrub happens inside ui_draw, after the loop's app_evaluate: a second app_evaluate would still run
//   stacks if the drawn frame were behind; that made the bone's child and the deformed meshes show different frames);
// - each linked duplicate shows its own result, and evaluating again runs neither stack (they used to replace each
//   other's result on every evaluation);
// - the time of each step (mean and worst) is logged.
// The last line says "scrub: OK" or "scrub: FALHOU".

static uint32_t scrub_stack_runs(const Scene* s) {
    uint32_t n = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].mesh >= 0) n += mods_eval_count(s, i);
    return n;
}

// An armature deforms a mesh that goes through the stack, over a frame range (the file's own scene is used then)
static bool scrub_scene_ready(const Scene* s) {
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || !mods_object_uses_stack(s, i, false)) continue;
        int ai = object_deform_armature(s, o);
        if (ai >= 0 && s->frame_end > s->frame_start) return true;
    }
    return false;
}

static bool scrub_step(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, f_from, f_to, n_steps, at, dup1, dup2, hat, sphere, arm, ws_tries;
    static bool built;
    static double t_last, t_sum, t_worst;
    static float cur_x, cur_y;
    static int steady, retries;
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    if (stage == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        built = !scrub_scene_ready(s);
        dup1 = dup2 = hat = sphere = arm = -1;
        if (built) {
            app_add_primitive(app, PRIM_UV_SPHERE);
            sphere = s->active;
            app_add_armature(app);
            arm = s->active;
            app_set_object_selection(app, sphere, false);
            app_set_object_selection(app, arm, true);
            app_parent_set(app, PARENT_OP_ARM_ENVELOPE);
            mods_add(s, sphere, MOD_SUBSURF);
            app_add_primitive(app, PRIM_CUBE);
            hat = s->active;
            s->objects[hat].loc = v3(0, 0, 1.2f);
            s->objects[hat].scale = v3(0.3f, 0.3f, 0.3f);
            Armature* a = object_armature(s, &s->objects[arm]);
            if (a) a->active = 0;
            app_set_object_selection(app, hat, false);
            app_set_object_selection(app, arm, true);
            app_parent_set(app, PARENT_OP_BONE);
            if (a && a->bone_count) { // the bone turns from frame 1 to 40
                anim_key_bone(s, arm, 0, 1.0f, KEY_ROT, 0, 0);
                quat_from_axis_angle(v3(1, 0, 0), 1.0f, a->bones[0].quat);
                anim_key_bone(s, arm, 0, 40.0f, KEY_ROT, 0, 0);
            }
            app_add_empty(app);
            int mirror = s->active;
            s->objects[mirror].loc = v3(6, 0, 0);
            app_add_primitive(app, PRIM_CUBE);
            dup1 = s->active;
            s->objects[dup1].loc = v3(3, 0, 0);
            int md = mods_add(s, dup1, MOD_MIRROR);
            if (md >= 0) s->mods.items[md].mirror.object = mirror;
            app_set_object_selection(app, dup1, false);
            if (scene_duplicate_selected_ex(s, true) > 0) dup2 = s->active;
            if (dup2 >= 0) s->objects[dup2].loc = v3(0, 4, 0); // the empty 6 and 3 units away: different mirrored halves
            s->frame_start = 1, s->frame_end = 40;
            app_set_frame(app, 1);
            app_evaluate(app);
            undo_push(app, "scrub: cena de teste");
        }
        app_set_object_selection(app, -1, false);
        f_from = s->frame_start, f_to = s->frame_end;
        if (f_to - f_from > 60) f_to = f_from + 60;
        app_set_frame(app, f_from);
        app_evaluate(app);
        at = 0, n_steps = 0, t_sum = t_worst = 0.0, ws_tries = 0, steady = 0, retries = 0;
        stage = 1;
        return true;
    }
    if (stage == 1) { // the linked duplicates: each its own result, and nothing runs again
        if (built && dup1 >= 0 && dup2 >= 0) {
            const Mesh* r1 = object_eval_mesh(s, &s->objects[dup1]);
            const Mesh* r2 = object_eval_mesh(s, &s->objects[dup2]);
            uint32_t runs0 = scrub_stack_runs(s);
            app_evaluate(app);
            app_evaluate(app);
            uint32_t again = scrub_stack_runs(s) - runs0;
            bool ok = s->objects[dup1].mesh == s->objects[dup2].mesh && r1 && r2 && r1 != r2 && r1->vert_count > 0 && again == 0;
            // each result is its own object's: the Mirror about the empty, in each object's space
            if (ok && r1->vert_count == r2->vert_count) {
                float dx = 0.0f;
                for (uint32_t v = 0; v < r1->vert_count; v++) dx = fmaxf(dx, fabsf(r1->co[v].x - r2->co[v].x));
                ok = dx > 0.5f;
            }
            if (!ok) bad++;
            sm_log("scrub: duas cópias ligadas com Mirror por um empty: resultados próprios (%u e %u vértices), avaliar de novo rodou %u pilha(s)%s",
                   r1 ? r1->vert_count : 0, r2 ? r2->vert_count : 0, again, ok ? "" : "  ERRADO");
        }
        stage = 2;
        return true;
    }
    // The mouse is held at its place before each igNewFrame (app_smoke_input: the system cursor's own events came after
    // the ones queued here and won); still, a step counts only when the frame that drew it had our position, and
    // pressing waits until the position held for 10 UI frames.
    if (stage == 2) { // the mouse on the ruler at the first frame, pressed once it holds there
        float x, y;
        if (!ui_timeline_ruler_point((float)f_from, &x, &y)) {
            if (++ws_tries == 30) app_set_workspace(app, WS_LAYOUT); // a workspace with a timeline
            if (ws_tries < 90) return true;
            sm_log("scrub: FALHOU (nenhuma linha do tempo na tela)");
            if (built) app_undo_goto(app, base_pos);
            stage = 0;
            return false;
        }
        x = floorf(x), y = floorf(y); // ImGui keeps the mouse on whole pixels
        steady = fabsf(io->MousePos.x - x) < 1.0f && fabsf(io->MousePos.y - y) < 1.0f ? steady + 1 : 0;
        cur_x = x, cur_y = y;
        app_smoke_hold_mouse(true, x, y);
        if (steady < 10) {
            if (++retries < 600) return true;
            sm_log("scrub: FALHOU (o mouse não ficou na régua: o cursor da janela mudou a posição)");
            app_smoke_hold_mouse(false, 0, 0);
            if (built) app_undo_goto(app, base_pos);
            stage = 0;
            return false;
        }
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
        retries = 0;
        stage = 3;
        return true;
    }
    if (stage == 3) { // dragging, a frame forth then back per step; a step takes two UI frames
        // A mouse event given now is read by the next UI frame's igNewFrame (this one's already ran) and its ui_draw
        // scrubs: this tick moves the mouse (sub 0), the next one only notes the time (sub 1), the one after checks the
        // frame that drew the step (sub 2) and moves the mouse again.
        static int sub;
        int span = f_to - f_from;
        if (at == 0) sub = 0;
        if (sub == 1) {
            app_smoke_hold_mouse(true, cur_x, cur_y);
            t_last = tl_time_seconds();
            sub = 2;
            return true;
        }
        if (sub == 2) { // the step was drawn: at its frame, and evaluating again runs no stack
            double dt = tl_time_seconds() - t_last;
            if (fabsf(io->MousePos.x - cur_x) >= 1.0f) { // another cursor event won this frame: the step again
                if (++retries > 200) {
                    sm_log("scrub: FALHOU (o cursor da janela tirou o mouse da régua %d vezes)", retries);
                    ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
                    app_smoke_hold_mouse(false, 0, 0);
                    bad++;
                    stage = 4;
                    return true;
                }
                app_smoke_hold_mouse(true, cur_x, cur_y);
                sub = 1;
                return true;
            }
            uint32_t runs0 = scrub_stack_runs(s);
            app_evaluate(app);
            uint32_t late = scrub_stack_runs(s) - runs0;
            int want = at <= span ? f_from + at : f_to - (at - span);
            n_steps++;
            t_sum += dt, t_worst = fmax(t_worst, dt);
            if (late || s->frame_current != want) {
                bad++;
                sm_log("scrub: passo %d: quadro %d (o mouse em %d), %u pilha(s) ainda no quadro anterior  ERRADO", at, s->frame_current, want, late);
            }
        }
        at++;
        if (at > 2 * span) {
            ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
            app_smoke_hold_mouse(false, 0, 0);
            stage = 4;
            return true;
        }
        int f = at <= span ? f_from + at : f_to - (at - span);
        if (ui_timeline_ruler_point((float)f, &cur_x, &cur_y)) {
            cur_x = floorf(cur_x), cur_y = floorf(cur_y);
            app_smoke_hold_mouse(true, cur_x, cur_y);
        }
        sub = 1;
        return true;
    }
    // stage 4: the result
    bool ok = n_steps > 0 && bad == 0;
    sm_log("scrub: %d passos arrastando a régua (%s), %.1f ms por passo em média, pior %.1f ms; %d passo(s) repetido(s) pelo cursor da janela",
           n_steps, built ? "cena de teste" : "a cena aberta", n_steps ? t_sum * 1000.0 / n_steps : 0.0, t_worst * 1000.0, retries);
    if (built) app_undo_goto(app, base_pos);
    sm_log(ok ? "scrub: OK (%d coisa(s) fora do esperado)" : "scrub: FALHOU (%d coisa(s) fora do esperado)", bad);
    stage = 0;
    return false;
}
