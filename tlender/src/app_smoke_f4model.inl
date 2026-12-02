// Plan block F4-8 (modeling, sculpting, lookdev) in the running program, by the functions the interface calls. One
// phase per item; each ends "<phase>: OK" or "<phase>: FALHOU" and undo takes everything away.

#include "mod_mesh.h"

// TLENDER_SMOKE=i26 (plan item I26): a cube's Displace limited to the Edit Mode selection (the panel's "Use the Edit
// Mode Selection") moves only the top vertices; a Subdivision copied as an instance to a second cube follows a change
// made on the first; Make Unique separates them.
static bool i26_step(App* app, int step) {
    static int bad, base_pos, a, b, disp, sub;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        a = s->object_count - 1;
        Mesh* m = &s->meshes[s->objects[a].mesh];
        app_set_mode(app, MODE_EDIT);
        for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = m->co[v].z > 0.0f; // the top face selected
        app_set_mode(app, MODE_OBJECT);
        disp = app_mod_add(app, MOD_DISPLACE);
        if (disp >= 0) s->mods.items[disp].displace.strength = 1.0f;
        app_mod_op(app, disp, MODOP_SEL_FROM_EDIT);
        app_evaluate(app);
        m = &s->meshes[s->objects[a].mesh];
        const Mesh* d = object_eval_mesh(s, &s->objects[a]);
        float top = 0.0f, bottom = 0.0f;
        for (uint32_t v = 0; d && d->vert_count == m->vert_count && v < d->vert_count; v++) {
            float mv = v3_len(v3_sub(d->co[v], m->co[v]));
            if (m->co[v].z > 0.0f) top = fmaxf(top, mv);
            else bottom = fmaxf(bottom, mv);
        }
        bool ok = disp >= 0 && s->mods.items[disp].sel_group[0] && top > 0.45f && bottom < 1e-6f;
        if (!ok) bad++;
        sm_log("i26: Displace só na seleção do Modo Edição (grupo \"%s\"): em cima %.3f m, embaixo %.6f m%s",
               disp >= 0 ? s->mods.items[disp].sel_group : "", top, bottom, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 4) return true; // the viewport draws the result for a few frames
    if (step == 4) {
        app_add_primitive(app, PRIM_CUBE);
        b = s->object_count - 1;
        s->objects[b].loc = v3(4, 0, 0);
        app_set_object_selection(app, b, false);
        app_set_object_selection(app, a, true); // a active, b selected
        sub = app_mod_add(app, MOD_SUBSURF);
        app_mod_op(app, sub, MODOP_INSTANCE_TO_SELECTED);
        int sa = mods_find(s, a, MOD_SUBSURF), sb = mods_find(s, b, MOD_SUBSURF);
        if (sa >= 0) {
            s->mods.items[sa].subsurf.levels = 3; // a change in the panel (ui_modifiers.c: changed -> mods_touch)
            mods_touch(s);
        }
        app_evaluate(app);
        const Mesh* da = object_eval_mesh(s, &s->objects[a]);
        const Mesh* db = object_eval_mesh(s, &s->objects[b]);
        bool ok = sa >= 0 && sb >= 0 && s->mods.items[sb].instance && s->mods.items[sb].subsurf.levels == 3 && da && db &&
                  db->face_count == 6u * 64u && mods_instance_users(s, sa) == 2;
        if (!ok) bad++;
        sm_log("i26: Subdivisão copiada como instância para o 2º cubo; nível 3 no 1º chega ao 2º (%u faces)%s", db ? db->face_count : 0,
               ok ? "" : "  ERRADO");
        sub = sb;
        return true;
    }
    if (step < 8) return true;
    if (step == 8) {
        app_mod_op(app, sub, MODOP_MAKE_UNIQUE);
        int sa = mods_find(s, a, MOD_SUBSURF), sb = mods_find(s, b, MOD_SUBSURF);
        if (sa >= 0) {
            s->mods.items[sa].subsurf.levels = 1;
            mods_touch(s);
        }
        app_evaluate(app);
        bool ok = sa >= 0 && sb >= 0 && !s->mods.items[sb].instance && s->mods.items[sb].subsurf.levels == 3;
        if (!ok) bad++;
        sm_log("i26: Tornar único: o 2º cubo fica com o nível 3 quando o 1º vai a 1%s", ok ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        bool back = s->object_count > 0 && (a >= s->object_count || mods_count_of(s, a) == 0);
        if (!back) bad++;
        sm_log(bad ? "i26: FALHOU (%d coisa(s) fora do esperado)" : "i26: OK (%d coisa(s) fora do esperado)", bad);
        return false;
    }
    return false;
}

// TLENDER_SMOKE=i27 (plan item I27): a cube cut by a cylinder through the Bool Tool's non-destructive path (the
// Boolean modifier with the cutter), then the panel's Smart Bevel width: the seam gets its strips and the result stays
// closed; width 0 gives the plain cut back.
static uint32_t i27_open_edges(const Mesh* m) {
    EdgeFaces t;
    if (!m || !mod_edge_faces(m, &t)) return UINT32_MAX;
    uint32_t open = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) open += t.uses[e] == 1;
    mod_edge_faces_free(&t);
    return open;
}

static bool i27_step(App* app, int step) {
    static int bad, base_pos, cube, cyl, mod;
    static uint32_t plain;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        app_add_primitive(app, PRIM_CYLINDER);
        cyl = s->object_count - 1;
        s->objects[cyl].scale = v3(0.5f, 0.5f, 1.5f);
        app_set_object_selection(app, cyl, false);
        app_set_object_selection(app, cube, true); // the cube active, the cylinder the cutter
        mod = app_mod_add(app, MOD_BOOLEAN);
        app_evaluate(app);
        const Mesh* d = object_eval_mesh(s, &s->objects[cube]);
        plain = d ? d->face_count : 0;
        bool ok = mod >= 0 && s->mods.items[mod].boolean.object == cyl && plain > 6;
        if (!ok) bad++;
        sm_log("i27: cubo furado pelo cilindro (Booleano com o selecionado): %u faces%s", plain, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 3) return true;
    if (step == 3) {
        mod = mods_find(s, cube, MOD_BOOLEAN);
        if (mod >= 0) {
            s->mods.items[mod].boolean.bevel_width = 0.05f; // the panel's Bevel Width (ui_modifiers.c: changed)
            mods_touch(s);
        }
        app_evaluate(app);
        const Mesh* d = object_eval_mesh(s, &s->objects[cube]);
        uint32_t open = i27_open_edges(d);
        bool ok = mod >= 0 && d && d->face_count > plain + 64 && open == 0;
        if (!ok) bad++;
        sm_log("i27: Smart Bevel 0,05 m: %u faces, %u arestas abertas%s", d ? d->face_count : 0, open, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 6) return true;
    if (step == 6) {
        if (mod >= 0) {
            s->mods.items[mod].boolean.bevel_width = 0.0f;
            mods_touch(s);
        }
        app_evaluate(app);
        const Mesh* d = object_eval_mesh(s, &s->objects[cube]);
        bool ok = d && d->face_count == plain;
        if (!ok) bad++;
        sm_log("i27: largura 0 volta ao corte simples (%u faces)%s", d ? d->face_count : 0, ok ? "" : "  ERRADO");
        app_undo_goto(app, base_pos);
        sm_log(bad ? "i27: FALHOU (%d coisa(s) fora do esperado)" : "i27: OK (%d coisa(s) fora do esperado)", bad);
        return false;
    }
    return false;
}

// TLENDER_SMOKE=i30 (plan item I30): a sphere in Sculpt Mode gets a layer from the panel's function, a "stroke" (the
// vertices of +X pushed out, written as a brush writes them), a second layer; the first's weight to 0 brings the
// sphere back, undo brings the weight and the shape back; off and on with the panel's toggle.
#include "app_sculpt.h"
#include "sculpt_layers.h"

static float i30_dist(const Mesh* m, const vec3* ref) {
    float e = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) e = fmaxf(e, v3_len(v3_sub(m->co[v], ref[v])));
    return e;
}

static bool i30_step(App* app, int step) {
    static int bad, base_pos, obj;
    static vec3* base;
    static vec3* shaped;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_UV_SPHERE);
        obj = s->object_count - 1;
        app_set_mode(app, MODE_SCULPT);
        return true;
    }
    if (step < 4) return true; // the session starts and draws
    Mesh* m = obj < s->object_count && s->objects[obj].mesh >= 0 ? &s->meshes[s->objects[obj].mesh] : NULL;
    if (step == 4) {
        free(base);
        free(shaped);
        base = m ? malloc(sizeof *base * m->vert_count) : NULL;
        shaped = m ? malloc(sizeof *shaped * m->vert_count) : NULL;
        bool added = base && shaped && app_sculpt_layer_op(app, SLOP_ADD, -1, 0.0f, true);
        if (base) memcpy(base, m->co, sizeof *base * m->vert_count);
        for (uint32_t v = 0; added && v < m->vert_count; v++) // the stroke, as the brushes write Mesh.co
            if (m->co[v].x > 0.3f) m->co[v] = v3_add(m->co[v], v3_scale(v3_norm(m->co[v]), 0.2f));
        if (added) {
            memcpy(shaped, m->co, sizeof *shaped * m->vert_count);
            mesh_update_positions(m);
            undo_push(app, "i30: traço");
        }
        bool second = added && app_sculpt_layer_op(app, SLOP_ADD, -1, 0.0f, true);
        const SculptLayers* l = m ? sculpt_layers_get(m) : NULL;
        bool ok = second && l && l->count == 2 && l->active == 1;
        if (!ok) bad++;
        sm_log("i30: duas camadas no Sculpt, o traço gravado na primeira (%d camadas)%s", l ? l->count : 0, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 5) {
        bool ok = m && app_sculpt_layer_op(app, SLOP_WEIGHT, 0, 0.0f, true) && i30_dist(m, base) < 1e-5f;
        if (!ok) bad++;
        sm_log("i30: peso 0 na primeira camada: a esfera de antes (desvio %.2e)%s", m && base ? i30_dist(m, base) : -1.0f, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 6) {
        app_undo(app);
        m = &s->meshes[s->objects[obj].mesh];
        const SculptLayers* l = sculpt_layers_get(m);
        bool ok = l && l->count == 2 && l->items[0].weight == 1.0f && i30_dist(m, shaped) < 1e-5f;
        if (!ok) bad++;
        sm_log("i30: desfazer volta o peso 1 e a forma com o traço (desvio %.2e)%s", i30_dist(m, shaped), ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 7) {
        bool off = app_sculpt_layer_op(app, SLOP_ENABLE, 0, 0.0f, true) && i30_dist(m, base) < 1e-5f;
        bool on = app_sculpt_layer_op(app, SLOP_ENABLE, 0, 1.0f, true) && i30_dist(m, shaped) < 1e-5f;
        bool ok = off && on;
        if (!ok) bad++;
        sm_log("i30: desligar e ligar a camada pelo painel%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 10) return true;
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    free(base);
    free(shaped);
    base = shaped = NULL;
    sm_log(bad ? "i30: FALHOU (%d coisa(s) fora do esperado)" : "i30: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=i31 (plan item I31): in Sculpt Mode the Paint brush (the toolbar's function) turns the color on in the
// view; the brush paints a sphere red through the session (the stroke the mouse makes, by its dabs); the visible half
// saved as a selection set comes back by the panel's function after everything is shown again; undo takes it away.
static bool i31_step(App* app, int step) {
    static int bad, base_pos, obj;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_UV_SPHERE);
        obj = s->object_count - 1;
        app_set_mode(app, MODE_SCULPT);
        return true;
    }
    if (step < 4) return true;
    Mesh* m = &s->meshes[s->objects[obj].mesh];
    if (step == 4) {
        SculptSettings* set = app_sculpt_settings(app);
        app_sculpt_set_tool(app, SB_PAINT);
        SculptSession* ss = app_sculpt_session(app);
        bool ok = set && ss && set->tool == SB_PAINT && set->show_color;
        if (ok) {
            set->paint_color[0] = 1.0f, set->paint_color[1] = 0.0f, set->paint_color[2] = 0.0f;
            set->symmetry = 0;
            set->brush[SB_PAINT].strength = 1.0f;
            SculptStrokeState st;
            memset(&st, 0, sizeof st);
            sculpt_stroke_begin(ss, &st, set, SB_PAINT, false, false);
            for (int k = 0; k < 4; k++) {
                SculptDab d;
                memset(&d, 0, sizeof d);
                d.location = v3(1, 0, 0);
                d.normal = v3(1, 0, 0);
                d.radius = 0.5f;
                d.pressure = 1.0f;
                d.view_dir = v3(-1, 0, 0);
                d.pixel_size = 0.005f;
                sculpt_stroke_dab(ss, &st, set, &d);
            }
            sculpt_stroke_end(ss, &st);
            undo_push(app, "i31: pintar");
        }
        const float* c = sculpt_polypaint_colors(m);
        uint32_t red = 0;
        for (uint32_t v = 0; c && v < m->vert_count; v++) red += c[v * 4] > 0.9f && c[v * 4 + 1] < 0.2f;
        ok = ok && c && red > 0 && red < m->vert_count / 2;
        if (!ok) bad++;
        sm_log("i31: pincel Pintar com a cor ligada na vista: %u de %u vértices vermelhos%s", red, m->vert_count, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 7) return true; // the painted leaves drawn with the color
    if (step == 7) {
        uint8_t* hide = sculpt_hide_ensure(m);
        uint32_t vis = 0;
        for (uint32_t f = 0; hide && f < m->face_count; f++) {
            uint32_t l = m->face_start[f];
            hide[f] = m->co[m->loops[l]].z < 0.0f; // the upper half visible
            vis += !hide[f];
        }
        bool saved = app_sculpt_selset_op(app, 0, "Cima");
        hide = sculpt_hide_ensure(m);
        if (hide) memset(hide, 0, m->face_count);
        bool shown = app_sculpt_selset_op(app, 1, "Cima");
        hide = sculpt_hide_ensure(m);
        uint32_t vis2 = 0;
        for (uint32_t f = 0; hide && f < m->face_count; f++) vis2 += !hide[f];
        bool ok = saved && shown && vis2 == vis && vis > 0 && vis < m->face_count;
        if (!ok) bad++;
        sm_log("i31: conjunto de seleção \"Cima\" guardado e mostrado de novo (%u de %u faces)%s", vis2, m->face_count, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 10) return true;
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    sm_log(bad ? "i31: FALHOU (%d coisa(s) fora do esperado)" : "i31: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=i43 (plan item I43): the Lookdev workspace (its sidebar tab drawn for a few frames), a turntable of the
// active cube by the panel's function, two variants (takes with a red and a blue material) rendered small on the CPU and
// kept as A and B, compared side by side into a PNG opened in the image library; the workspace and undo go back.
#include "lookdev.h"
#include "takes.h"
#include "ui_lookdev.h"

static bool i43_render_small(Scene* s, int cam, float** rgb, int* w, int* h) {
    RenderSettings keep = s->render;
    s->render.res_x = 64, s->render.res_y = 48, s->render.res_percent = 100;
    s->render.samples = 4;
    s->render.device = RENDER_CPU;
    s->render.denoise = false;
    int act = s->active;
    s->active = cam;
    char err[160] = "";
    RenderJob* job = render_start(s, 0, err, sizeof err);
    s->active = act;
    s->render = keep;
    if (!job) return false;
    RenderStatus st;
    for (;;) {
        render_get_status(job, &st);
        if (st.finished) break;
        double t = tl_time_seconds();
        while (tl_time_seconds() - t < 0.01) tl_yield();
    }
    *w = st.width, *h = st.height;
    *rgb = malloc(sizeof **rgb * 3 * (size_t)st.width * (size_t)st.height);
    if (*rgb) render_read(job, *rgb, NULL, NULL);
    render_free(job);
    return *rgb != NULL;
}

static bool i43_step(App* app, int step) {
    static int bad, base_pos, cube, ws, cam;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        ws = app->workspace;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        app_set_workspace(app, WS_LOOKDEV);
        bool ok = app->workspace == WS_LOOKDEV;
        if (!ok) bad++;
        sm_log("i43: aba Lookdev aberta%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 4) return true; // the sidebar draws the Lookdev tab
    if (step == 4) {
        bool made = app_lookdev_turntable(app, 24, 15.0f);
        cam = -1;
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].type == OBJ_CAMERA && strstr(s->objects[i].name, "Turntable")) cam = i;
        int pivot = lookdev_turntable_pivot(s, cube);
        bool ok = made && cam >= 0 && pivot >= 0 && s->objects[cam].parent == pivot && s->frame_end == s->frame_start + 23;
        if (!ok) bad++;
        sm_log("i43: turntable de 24 quadros do cubo ativo pelo painel%s", ok ? "" : "  ERRADO");
        bool refused = !app_lookdev_snapshot(app, false) || app->render_color; // no render yet: refused (unless there is one)
        if (!refused) bad++;
        return true;
    }
    if (step == 5) {
        int red = scene_add_material(s, "LD Vermelho"), blue = scene_add_material(s, "LD Azul");
        int ta = take_add(s, "LD A"), tb = take_add(s, "LD B");
        scene_select_only(s, cube);
        object_set_material(&s->objects[cube], red);
        take_capture(s, ta, cam, false);
        object_set_material(&s->objects[cube], blue);
        take_capture(s, tb, cam, false);
        float *a = NULL, *b = NULL;
        int wa = 0, ha = 0, wb = 0, hb = 0, missing = 0;
        bool ra = take_apply(s, ta, &missing) && i43_render_small(s, cam, &a, &wa, &ha);
        bool rb = take_apply(s, tb, &missing) && i43_render_small(s, cam, &b, &wb, &hb);
        LookdevAB* ab = ui_lookdev_ab();
        bool kept = ra && rb && lookdev_shot_take(&ab->a, a, wa, ha, "LD A") && lookdev_shot_take(&ab->b, b, wb, hb, "LD B");
        free(a), free(b);
        char path[TL_PATH_MAX];
        const char* tmp = getenv("TEMP");
        snprintf(path, sizeof path, "%s/tlender_i43_ab.png", tmp && tmp[0] ? tmp : ".");
        int before = s->image_count;
        bool cmp = kept && app_lookdev_compare(app, path);
        bool ok = cmp && s->image_count == before + 1;
        if (!ok) bad++;
        sm_log("i43: duas variantes renderizadas (%dx%d) e comparadas lado a lado em %s%s", wa, ha, path, ok ? "" : "  ERRADO");
        remove(path);
        lookdev_shot_free(&ab->a);
        lookdev_shot_free(&ab->b);
        return true;
    }
    if (step < 8) return true;
    app_set_workspace(app, ws);
    app_undo_goto(app, base_pos);
    sm_log(bad ? "i43: FALHOU (%d coisa(s) fora do esperado)" : "i43: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=i44 (plan item I44): a cylinder gets a Nonlinear bend and a Tension modifier from the Add Modifier
// function; bending it (the pose) makes the side toward the bend squashed and the other stretched in the attributes the
// materials read; straight again, the tension goes back to 0.
static bool i44_step(App* app, int step) {
    static int bad, base_pos, obj, nl;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CYLINDER);
        obj = s->object_count - 1;
        nl = app_mod_add(app, MOD_NONLINEAR);
        int t = app_mod_add(app, MOD_TENSION);
        bool ok = nl >= 0 && t >= 0;
        if (!ok) bad++;
        sm_log("i44: Nonlinear e Tension no cilindro pelo menu de modificadores%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 3) return true;
    if (step == 3 || step == 6) {
        nl = mods_find(s, obj, MOD_NONLINEAR);
        if (nl >= 0) {
            s->mods.items[nl].nonlinear.curvature = step == 3 ? 0.5f * TL_PI : 0.0f;
            mods_touch(s);
        }
        app_evaluate(app);
        const Mesh* d = object_eval_mesh(s, &s->objects[obj]);
        const Mesh* base = &s->meshes[s->objects[obj].mesh];
        const MeshAttr* sq = d ? mesh_attr_find(d, "tension_squash") : NULL;
        const MeshAttr* st = d ? mesh_attr_find(d, "tension_stretch") : NULL;
        float max_sq = 0.0f, max_st = 0.0f;
        for (uint32_t v = 0; sq && st && v < base->vert_count; v++) {
            if (base->co[v].x > 0.5f) max_sq = fmaxf(max_sq, sq->data[v]);
            if (base->co[v].x < -0.5f) max_st = fmaxf(max_st, st->data[v]);
        }
        bool ok = sq && st && (step == 3 ? max_sq > 0.05f && max_st > 0.05f : max_sq < 1e-6f && max_st < 1e-6f);
        if (!ok) bad++;
        sm_log("i44: %s: encolhido de um lado %.3f, esticado do outro %.3f%s", step == 3 ? "curvado 90 graus" : "reto de novo", max_sq, max_st,
               ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 8) return true;
    app_undo_goto(app, base_pos);
    sm_log(bad ? "i44: FALHOU (%d coisa(s) fora do esperado)" : "i44: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=i38 (plan item I38): a WAV with a 100 Hz tone then a 5 kHz tone, baked by the Graph Editor popup's
// function into the active cube's Z location (band 50-200 Hz): playing the timeline, the cube is up in the first second
// and down in the second.
#include "audio.h"
#include "sound_bake.h"
#include "ui_soundbake.h"

static bool i38_step(App* app, int step) {
    static int bad, base_pos, cube, f_start, f_end, f_cur;
    static char path[TL_PATH_MAX];
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        f_start = s->frame_start, f_end = s->frame_end, f_cur = s->frame_current;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        int rate = 48000, n = 2 * rate;
        float* pcm = malloc(sizeof *pcm * n);
        for (int i = 0; pcm && i < n; i++) {
            float t = (float)i / (float)rate;
            pcm[i] = 0.8f * (i < rate ? sinf(2.0f * TL_PI * 100.0f * t) : sinf(2.0f * TL_PI * 5000.0f * t));
        }
        const char* tmp = getenv("TEMP");
        snprintf(path, sizeof path, "%s/tlender_i38.wav", tmp && tmp[0] ? tmp : ".");
        char err[160] = "";
        bool wrote = pcm && audio_write_wav(path, pcm, n, 1, rate, AUDIO_WAV_F32, err, sizeof err);
        free(pcm);
        s->frame_start = 1;
        s->frame_end = (int)(2.0f * (s->fps > 0.0f ? s->fps : 24.0f));
        SoundBakeSettings b;
        sound_bake_defaults(&b);
        b.low_hz = 50.0f, b.high_hz = 200.0f, b.amplitude = 2.0f;
        bool baked = wrote && app_sound_bake(app, path, CH_LOC_Z, &b);
        bool ok = baked;
        if (!ok) bad++;
        sm_log("i38: som de 2 s assado na localização Z do cubo (grave de 50 a 200 Hz)%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 3) return true;
    if (step == 3 || step == 5) {
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        app_set_frame(app, step == 3 ? (int)(0.5f * fps) : (int)(1.5f * fps)); // the middle of each second
        return true;
    }
    if (step == 4 || step == 6) {
        float z = s->objects[cube].loc.z;
        bool ok = step == 4 ? z > 1.2f : z < 0.3f;
        if (!ok) bad++;
        sm_log("i38: quadro %d (%s): Z do cubo %.3f m%s", s->frame_current, step == 4 ? "grave" : "agudo", z, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 9) return true;
    remove(path);
    app_undo_goto(app, base_pos);
    s->frame_start = f_start, s->frame_end = f_end;
    app_set_frame(app, f_cur);
    sm_log(bad ? "i38: FALHOU (%d coisa(s) fora do esperado)" : "i38: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=i40 (plan item I40): File > Export's After Effects (.jsx) and OpenTimelineIO (.otio) formats run on the
// open scene (its camera and a selected cube; a movie strip in the sequencer), and the .otio comes back by the import
// format onto a new channel; undo takes the import away.
#include "io_formats.h"
#include "io_otio.h"
#include "sequencer.h"

static bool i40_step(App* app, int step) {
    static int bad, base_pos;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        int cube = s->object_count - 1;
        bool has_cam = false;
        for (int i = 0; i < s->object_count; i++) has_cam |= s->objects[i].type == OBJ_CAMERA;
        if (!has_cam) app_add_camera(app);
        app_set_object_selection(app, cube, false);
        const char* tmp = getenv("TEMP");
        char jsx[TL_PATH_MAX], otio[TL_PATH_MAX], err[192] = "";
        snprintf(jsx, sizeof jsx, "%s/tlender_i40.jsx", tmp && tmp[0] ? tmp : ".");
        snprintf(otio, sizeof otio, "%s/tlender_i40.otio", tmp && tmp[0] ? tmp : ".");
        IoExportOptions eo;
        memset(&eo, 0, sizeof eo);
        eo.frame_start = 1, eo.frame_end = 0; // the scene's range
        const IoFormat* ae = io_format(IO_FMT_AEJSX);
        bool ok1 = ae && ae->export_file && ae->export_file(s, jsx, &eo, NULL, err, sizeof err);
        sm_log("i40: Exportar > After Effects (.jsx)%s%s", ok1 ? "" : "  ERRADO ", ok1 ? "" : err);
        if (!ok1) bad++;
        Sequencer* q = scene_sequencer(s);
        int mv = q ? seq_strip_add_visual(q, SEQ_TYPE_MOVIE, 1, 1.0, 24.0, "Plano") : -1;
        if (mv >= 0) snprintf(q->strips[mv].vis.path, sizeof q->strips[mv].vis.path, "%s", "C:/filmes/plano.mov");
        undo_push(app, "i40: strip");
        const IoFormat* ot = io_format(IO_FMT_OTIO);
        bool ok2 = mv >= 0 && ot && ot->export_file && ot->export_file(s, otio, &eo, NULL, err, sizeof err);
        int before = q ? q->strip_count : 0;
        IoImportOptions io;
        memset(&io, 0, sizeof io);
        bool ok3 = ok2 && ot->import_file && ot->import_file(s, otio, &io, NULL, err, sizeof err);
        q = scene_sequencer(s);
        bool ok = ok2 && ok3 && q && q->strip_count == before + 1 && q->strips[q->strip_count - 1].channel == 2;
        if (!ok) bad++;
        sm_log("i40: Exportar e Importar > OpenTimelineIO (.otio): o strip volta no canal 2%s%s", ok ? "" : "  ERRADO ", ok ? "" : err);
        remove(jsx);
        remove(otio);
        return true;
    }
    if (step < 3) return true;
    app_undo_goto(app, base_pos);
    Sequencer* q = scene_sequencer(s);
    for (int i = q ? q->strip_count - 1 : -1; i >= 0; i--) // the strips the phase made (not in the undo of every build)
        if (strcmp(q->strips[i].vis.path, "C:/filmes/plano.mov") == 0) seq_strip_remove(q, i);
    sm_log(bad ? "i40: FALHOU (%d coisa(s) fora do esperado)" : "i40: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
