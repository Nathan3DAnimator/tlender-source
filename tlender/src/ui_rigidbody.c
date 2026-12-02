// Rigid bodies in the UI: the Physics tab's Rigid Body and Rigid Body Constraint panels (with the scene's Rigid Body
// World), Object > Rigid Body, Add > Simulation > Rigid Bodies, the Quick Effects and the viewport overlays of the
// collision shapes and the contacts. Everything goes through app_sim.h and two hooks in ui.c.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_sim.h"
#include "platform.h"
#include "i18n.h"
#include "rigidbody.h"
#include "rigidbody_ops.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"
#include "ui.h"
#include "view3d.h"

static bool r_panel(const char* id, const char* label, bool open, bool* toggle) {
    if (ui_panel_begin(id, label, open, toggle)) return true;
    ui_panel_end();
    return false;
}

static void r_edited(App* app, const char* label) {
    if (ui_prop_edited()) undo_push(app, label);
}

static bool r_float(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    bool r = ui_prop_float(label, v, speed, lo, hi, fmt);
    r_edited(app, N_("Ajuste de corpo rígido"));
    return r;
}

static bool r_int(App* app, const char* label, int* v, float speed, int lo, int hi) {
    bool r = ui_prop_int(label, v, speed, lo, hi, "%d");
    r_edited(app, N_("Ajuste de corpo rígido"));
    return r;
}

static bool r_check(App* app, const char* label, bool* v) {
    bool r = ui_prop_check(label, v);
    if (r) undo_push(app, N_("Ajuste de corpo rígido"));
    return r;
}

static bool r_combo_u8(App* app, const char* label, uint8_t* v, const char* const* items, int count) {
    int x = *v;
    const char* lab[16];
    for (int i = 0; i < count && i < 16; i++) lab[i] = TR(items[i]);
    bool r = ui_prop_combo(label, &x, lab, count);
    if (r) {
        *v = (uint8_t)x;
        undo_push(app, N_("Ajuste de corpo rígido"));
    }
    return r;
}

static bool r_combo_int(App* app, const char* label, int* v, const char* const* items, int count) {
    const char* lab[16];
    for (int i = 0; i < count && i < 16; i++) lab[i] = TR(items[i]);
    bool r = ui_prop_combo(label, v, lab, count);
    if (r) undo_push(app, N_("Ajuste de corpo rígido"));
    return r;
}

// An object picker: the objects with a rigid body (-1: none).
static bool r_object(App* app, const char* label, int* obj) {
    Scene* s = &app->scene;
    ui_prop_label(label);
    char id[64];
    snprintf(id, sizeof id, "##%s_obj", label);
    const char* cur = *obj >= 0 && *obj < s->object_count ? s->objects[*obj].name : TR("(nenhum)");
    bool changed = false;
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo(id, cur, 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), *obj < 0, 0, V2(0, 0))) *obj = -1, changed = true;
        for (int i = 0; i < s->object_count; i++) {
            if (s->objects[i].rigid.type == RB_NONE) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, *obj == i, 0, V2(0, 0))) *obj = i, changed = true;
            igPopID();
        }
        igEndCombo();
    }
    if (changed) undo_push(app, N_("Restrição de corpo rígido"));
    return changed;
}

static void density_menu(App* app) {
    for (int i = 0; i < rigid_density_count(); i++) {
        char label[96];
        snprintf(label, sizeof label, "%s (%.0f kg/m³)", TR(rigid_density_name(i)), rigid_density_value(i));
        if (ui_menu_item(ICON_NONE, label, -1, false, true)) {
            int n = rigid_ops_calc_mass(&app->scene, rigid_density_value(i));
            undo_push(app, N_("Calcular massa"));
            app_set_status(app, TR("Massa calculada em %d objeto(s)"), n);
        }
    }
}

// --- World (the scene's): drawn under the body and constraint panels --------------------------------------------------
static void bake_job(App* app, void* user) {
    (void)user;
    char err[160] = "";
    double t0 = tl_time_seconds();
    if (rigid_bake(&app->scene, task_busy_id(), err, sizeof err))
        app_set_status(app, TR("Bake dos corpos rígidos: %d quadros em %.1f s"), app->scene.rigid.frame_end - app->scene.rigid.frame_start + 1,
                       tl_time_seconds() - t0);
    else app_set_status(app, "%s: %s", TR("Bake dos corpos rígidos"), err[0] ? TR(err) : TR("falhou"));
}

static void draw_world(App* app) {
    Scene* s = &app->scene;
    RigidWorld* w = &s->rigid;
    if (!r_panel("rb_world", TR("Mundo de corpos rígidos"), false, &w->enabled)) return;
    float sc = app->ui_scale;
    r_int(app, TR("Subpassos por quadro"), &w->substeps, 0.2f, 1, 200);
    r_int(app, TR("Iterações do solver"), &w->solver_iterations, 0.2f, 1, 100);
    r_float(app, TR("Velocidade"), &w->time_scale, 0.01f, 0.0f, 100.0f, "%.3f");
    r_int(app, TR("Quadro inicial"), &w->frame_start, 0.5f, -100000, 100000);
    r_int(app, TR("Quadro final"), &w->frame_end, 0.5f, -100000, 100000);
    r_check(app, TR("Dormir em repouso"), &w->auto_sleep);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Corpos parados param de ser calculados até algo os tocar (mais rápido)"));
    r_check(app, TR("Inércia com a escala"), &w->scaled_inertia);
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Desligado (Blender): a inércia é a da forma antes da escala do objeto. Ligado: a física da forma escalada"));
    r_int(app, TR("Cache (MB)"), &w->cache_mb, 4.0f, 16, 65536);
    r_check(app, TR("Mostrar formas de colisão"), &w->show_shapes);
    r_check(app, TR("Mostrar contatos"), &w->show_contacts);
    r_check(app, TR("Bake no disco"), &w->bake_disk);
    if (w->bake_disk) {
        if (ui_prop_text(TR("Pasta"), w->bake_dir, (int)sizeof w->bake_dir)) undo_push(app, N_("Ajuste de corpo rígido"));
    }
    RigidInfo info;
    rigid_info(s, &info);
    igTextDisabled(TR("%d corpos, %d acordados, %d contatos, %d restrições (%d quebradas)"), info.bodies, info.awake, info.contacts,
                   info.joints, info.broken);
    igTextDisabled(TR("%d quadros no cache, %.1f MB, %.2f ms por quadro%s"), info.frames_cached, (double)info.memory / (1024.0 * 1024.0),
                   info.ms_step, info.baked ? TR(" (bake)") : "");
    float bw = (igGetContentRegionAvail().x - 8.0f * sc) / 3.0f;
    if (ui_button(info.baked ? TR("Bake feito") : TR("Bake"), ICON_RB_WORLD, bw) && !info.baked)
        app_busy_run(app, N_("Bake dos corpos rígidos"), NULL, TASK_CANCELLABLE, bake_job, NULL);
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Liberar bake"), ICON_NONE, bw)) {
        rigid_free_bake(s);
        app_set_status(app, "%s", TR("Bake dos corpos rígidos liberado"));
    }
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Limpar cache"), ICON_NONE, bw)) rigid_reset_cache(s);
    ui_panel_end();
}

// --- Rigid Body ------------------------------------------------------------------------------------------------------
static bool rp_available(App* app, int o) { return object_has_mesh(&app->scene.objects[o]); }
static bool rp_enabled(App* app, int o) { return app->scene.objects[o].rigid.type != RB_NONE; }

static void rp_toggle(App* app, int o) {
    Scene* s = &app->scene;
    Object* ob = &s->objects[o];
    if (ob->rigid.type != RB_NONE) {
        for (int k = s->rigid.constraint_count - 1; k >= 0; k--)
            if (s->rigid.constraints[k].object1 == o || s->rigid.constraints[k].object2 == o) rigid_constraint_remove(s, k);
        ob->rigid.type = RB_NONE;
        undo_push(app, N_("Remover corpo rígido"));
    } else {
        rigid_body_defaults(&ob->rigid, RB_ACTIVE);
        s->rigid.enabled = true;
        undo_push(app, N_("Corpo rígido"));
    }
}

static void rp_draw(App* app, int o) {
    Object* ob = &app->scene.objects[o];
    RigidBodySettings* rb = &ob->rigid;
    if (r_panel("rb_body", TR("Corpo rígido"), true, NULL)) {
        static const char* const types[] = { N_("Ativo"), N_("Passivo") };
        int t = rb->type == RB_PASSIVE ? 1 : 0;
        if (r_combo_int(app, TR("Tipo"), &t, types, 2)) {
            rb->type = t ? RB_PASSIVE : RB_ACTIVE;
            rb->enabled = !t;
        }
        if (r_panel("rb_settings", TR("Configurações"), true, NULL)) {
            if (rb->type == RB_ACTIVE) {
                r_float(app, TR("Massa"), &rb->mass, 0.05f, 0.001f, 1e7f, "%.3f kg");
                r_check(app, TR("Dinâmico"), &rb->enabled);
            }
            r_check(app, TR("Animado"), &rb->kinematic);
            if (ui_begin_menu(ICON_NONE, TR("Calcular massa"), rb->type == RB_ACTIVE)) {
                density_menu(app);
                ui_end_menu();
            }
            ui_panel_end();
        }
        if (r_panel("rb_collisions", TR("Colisões"), true, NULL)) {
            const char* shapes[RB_SHAPE_COUNT];
            for (int k = 0; k < RB_SHAPE_COUNT; k++) shapes[k] = rigid_shape_name(k);
            r_combo_u8(app, TR("Forma"), &rb->shape, shapes, RB_SHAPE_COUNT);
            if (rb->shape == RB_SHAPE_CONVEXH || rb->shape == RB_SHAPE_TRIMESH) {
                static const char* const src[] = { N_("Base"), N_("Deformada"), N_("Final") };
                r_combo_u8(app, TR("Origem"), &rb->mesh_source, src, 3);
            }
            if (rb->shape == RB_SHAPE_TRIMESH) r_check(app, TR("Deformando"), &rb->use_deform);
            if (rb->shape == RB_SHAPE_COMPOUND)
                igTextDisabled("%s", TR("Os filhos com corpo rígido; sem eles, a malha em peças convexas (anéis em cápsulas)"));
            igSeparatorText(TR("Superfície"));
            r_float(app, TR("Atrito"), &rb->friction, 0.01f, 0.0f, 100.0f, "%.3f");
            r_float(app, TR("Ricochete"), &rb->restitution, 0.01f, 0.0f, 100.0f, "%.3f");
            igSeparatorText(TR("Sensibilidade"));
            r_check(app, TR("Margem de colisão"), &rb->use_margin);
            if (rb->use_margin || rb->shape == RB_SHAPE_TRIMESH || rb->shape == RB_SHAPE_CONE)
                r_float(app, TR("Margem"), &rb->margin, 0.001f, 0.0f, 1.0f, "%.3f m");
            igSeparatorText(TR("Coleções de colisão"));
            float bs = 18.0f * app->ui_scale;
            for (int k = 0; k < 20; k++) {
                if (k % 10) igSameLine(0.0f, 2.0f * app->ui_scale);
                bool on = (rb->collision_collections >> k) & 1u;
                char id[24];
                snprintf(id, sizeof id, "%d##rbcc%d", k + 1, k);
                igPushStyleColor_U32(ImGuiCol_Button, on ? g_theme.sel : g_theme.widget);
                if (igButton(id, V2(bs, bs))) {
                    rb->collision_collections ^= 1u << k;
                    undo_push(app, N_("Ajuste de corpo rígido"));
                }
                igPopStyleColor(1);
            }
            ui_panel_end();
        }
        if (rb->type == RB_ACTIVE && r_panel("rb_dynamics", TR("Dinâmica"), false, NULL)) {
            r_check(app, TR("Desativação"), &rb->use_deactivation);
            if (rb->use_deactivation) {
                r_check(app, TR("Começar desativado"), &rb->start_deactivated);
                r_float(app, TR("Velocidade linear"), &rb->deactivate_linear_velocity, 0.01f, 0.0f, 100.0f, "%.3f");
                r_float(app, TR("Velocidade angular"), &rb->deactivate_angular_velocity, 0.01f, 0.0f, 100.0f, "%.3f");
            }
            igSeparatorText(TR("Amortecimento"));
            r_float(app, TR("Translação"), &rb->linear_damping, 0.01f, 0.0f, 1.0f, "%.3f");
            r_float(app, TR("Rotação"), &rb->angular_damping, 0.01f, 0.0f, 1.0f, "%.3f");
            ui_panel_end();
        }
        ui_panel_end();
    }
    draw_world(app);
}

// --- Rigid Body Constraint ----------------------------------------------------------------------------------------------
static bool cp_available(App* app, int o) {
    int t = app->scene.objects[o].type;
    return t == OBJ_EMPTY || t == OBJ_MESH;
}
static bool cp_enabled(App* app, int o) { return rigid_constraint_of_owner(&app->scene, o) >= 0; }

static void cp_toggle(App* app, int o) {
    Scene* s = &app->scene;
    if (rigid_constraint_of_owner(s, o) >= 0) {
        rigid_ops_constraint_off(s, o);
        undo_push(app, N_("Remover restrição de corpo rígido"));
    } else {
        int k = rigid_ops_constraint_on(s, o, RBC_FIXED);
        // Blender fills the bodies from the selection when two are selected
        int sel[2], n = 0;
        for (int i = 0; i < s->object_count && n < 2; i++)
            if (s->objects[i].selected && i != o && s->objects[i].rigid.type != RB_NONE) sel[n++] = i;
        if (k >= 0 && n == 2) {
            s->rigid.constraints[k].object1 = sel[0];
            s->rigid.constraints[k].object2 = sel[1];
        }
        s->rigid.enabled = true;
        undo_push(app, N_("Restrição de corpo rígido"));
    }
}

static void axis_limits(App* app, RigidConstraint* c, int a, const char* name) {
    char lab[64];
    snprintf(lab, sizeof lab, "%s", TR(name));
    if (r_check(app, lab, &c->use_limit[a])) c->enabled = c->enabled;
    if (!c->use_limit[a]) return;
    bool ang = a >= 3;
    float lo = ang ? TL_RAD2DEG(c->limit_lo[a]) : c->limit_lo[a], hi = ang ? TL_RAD2DEG(c->limit_hi[a]) : c->limit_hi[a];
    char l1[64], l2[64];
    snprintf(l1, sizeof l1, "%s##lo%d", TR("Mínimo"), a);
    snprintf(l2, sizeof l2, "%s##hi%d", TR("Máximo"), a);
    if (ui_prop_float(l1, &lo, ang ? 0.5f : 0.01f, -1e6f, 1e6f, ang ? "%.1f°" : "%.3f m")) c->limit_lo[a] = ang ? TL_DEG2RAD(lo) : lo;
    r_edited(app, N_("Restrição de corpo rígido"));
    if (ui_prop_float(l2, &hi, ang ? 0.5f : 0.01f, -1e6f, 1e6f, ang ? "%.1f°" : "%.3f m")) c->limit_hi[a] = ang ? TL_DEG2RAD(hi) : hi;
    r_edited(app, N_("Restrição de corpo rígido"));
}

static void cp_draw(App* app, int o) {
    Scene* s = &app->scene;
    int k = rigid_constraint_of_owner(s, o);
    if (k < 0) return;
    RigidConstraint* c = &s->rigid.constraints[k];
    if (r_panel("rb_con", TR("Restrição de corpo rígido"), true, NULL)) {
        const char* types[RBC_TYPE_COUNT];
        for (int t = 0; t < RBC_TYPE_COUNT; t++) types[t] = rigid_constraint_type_name(t);
        r_combo_u8(app, TR("Tipo"), &c->type, types, RBC_TYPE_COUNT);
        r_check(app, TR("Ligada"), &c->enabled);
        r_check(app, TR("Desativar colisões"), &c->disable_collisions);
        r_check(app, TR("Quebrável"), &c->breakable);
        if (c->breakable) r_float(app, TR("Limiar"), &c->breaking_threshold, 0.1f, 0.0f, 1e9f, "%.2f");
        r_check(app, TR("Iterações próprias"), &c->use_override_solver_iterations);
        if (c->use_override_solver_iterations) r_int(app, TR("Iterações"), &c->solver_iterations, 0.2f, 1, 1000);
        igSeparatorText(TR("Objetos"));
        r_object(app, TR("Primeiro"), &c->object1);
        r_object(app, TR("Segundo"), &c->object2);
        bool lims = c->type != RBC_FIXED && c->type != RBC_POINT && c->type != RBC_MOTOR;
        if (lims && r_panel("rb_con_limits", TR("Limites"), true, NULL)) {
            switch (c->type) {
            case RBC_HINGE: axis_limits(app, c, RBC_AXIS_ANG_Z, N_("Angular Z")); break;
            case RBC_SLIDER: axis_limits(app, c, RBC_AXIS_LIN_X, N_("Linear X")); break;
            case RBC_PISTON:
                axis_limits(app, c, RBC_AXIS_LIN_X, N_("Linear X"));
                axis_limits(app, c, RBC_AXIS_ANG_X, N_("Angular X"));
                break;
            default: {
                static const char* const names[RBC_AXES] = { N_("Linear X"), N_("Linear Y"), N_("Linear Z"),
                                                             N_("Angular X"), N_("Angular Y"), N_("Angular Z") };
                for (int a = 0; a < RBC_AXES; a++) axis_limits(app, c, a, names[a]);
                break;
            }
            }
            ui_panel_end();
        }
        if (c->type == RBC_GENERIC_SPRING && r_panel("rb_con_springs", TR("Molas"), true, NULL)) {
            static const char* const st[] = { N_("Blender 2.7"), N_("Blender 2.8") };
            r_combo_int(app, TR("Tipo de mola"), &c->spring_type, st, 2);
            static const char* const names[RBC_AXES] = { N_("Linear X"), N_("Linear Y"), N_("Linear Z"),
                                                         N_("Angular X"), N_("Angular Y"), N_("Angular Z") };
            for (int a = 0; a < RBC_AXES; a++) {
                igPushID_Int(a);
                r_check(app, TR(names[a]), &c->use_spring[a]);
                if (c->use_spring[a]) {
                    r_float(app, TR("Rigidez"), &c->spring_stiffness[a], 0.5f, 0.0f, 1e9f, "%.2f");
                    r_float(app, TR("Amortecimento"), &c->spring_damping[a], 0.01f, 0.0f, 1e6f, "%.3f");
                }
                igPopID();
            }
            ui_panel_end();
        }
        if (c->type == RBC_MOTOR && r_panel("rb_con_motor", TR("Motor"), true, NULL)) {
            r_check(app, TR("Linear"), &c->use_motor_lin);
            if (c->use_motor_lin) {
                r_float(app, TR("Velocidade alvo##lin"), &c->motor_lin_target_velocity, 0.05f, -1e5f, 1e5f, "%.3f m/s");
                r_float(app, TR("Impulso máximo##lin"), &c->motor_lin_max_impulse, 0.05f, 0.0f, 1e9f, "%.3f");
            }
            r_check(app, TR("Angular"), &c->use_motor_ang);
            if (c->use_motor_ang) {
                r_float(app, TR("Velocidade alvo##ang"), &c->motor_ang_target_velocity, 0.05f, -1e5f, 1e5f, "%.3f rad/s");
                r_float(app, TR("Impulso máximo##ang"), &c->motor_ang_max_impulse, 0.05f, 0.0f, 1e9f, "%.3f");
            }
            ui_panel_end();
        }
        ui_panel_end();
    }
    if (s->objects[o].rigid.type == RB_NONE) draw_world(app);
}

// --- Object > Rigid Body ------------------------------------------------------------------------------------------------
static void add_chain_between(App* app) {
    Scene* s = &app->scene;
    int sel[2], n = 0;
    for (int i = 0; i < s->object_count && n < 2; i++)
        if (s->objects[i].selected) sel[n++] = i;
    RigidChainSettings c;
    rigid_chain_defaults(&c);
    if (n == 1 && s->objects[sel[0]].type == OBJ_CURVE) {
        c.curve = sel[0];
        c.pin_start = false;
    } else if (n == 2) {
        c.from = object_world_pos(&s->objects[sel[0]]);
        c.to = object_world_pos(&s->objects[sel[1]]);
        c.anchor_a = s->objects[sel[0]].rigid.type != RB_NONE ? sel[0] : -1;
        c.anchor_b = s->objects[sel[1]].rigid.type != RB_NONE ? sel[1] : -1;
        c.pin_end = true;
    } else {
        c.from = s->cursor;
        c.to = v3_add(s->cursor, v3(0, 0, -3.0f));
    }
    int first = rigid_ops_add_chain(s, &c);
    if (first >= 0) {
        undo_push(app, N_("Corrente"));
        app_set_status(app, "%s", TR("Corrente adicionada"));
    }
}

void ui_rigidbody_object_menu(App* app) {
    Scene* s = &app->scene;
    bool sel = scene_selected_count(s) > 0;
    if (!ui_begin_menu(ICON_RB_BODY, TR("Corpo rígido"), true)) return;
    if (ui_menu_item(ICON_RB_BODY, TR("Adicionar ativo"), -1, false, sel)) {
        int n = rigid_ops_add(s, RB_ACTIVE);
        undo_push(app, N_("Adicionar corpo rígido ativo"));
        app_set_status(app, TR("%d corpo(s) rígido(s) ativo(s)"), n);
    }
    if (ui_menu_item(ICON_RB_PASSIVE, TR("Adicionar passivo"), -1, false, sel)) {
        int n = rigid_ops_add(s, RB_PASSIVE);
        undo_push(app, N_("Adicionar corpo rígido passivo"));
        app_set_status(app, TR("%d corpo(s) rígido(s) passivo(s)"), n);
    }
    if (ui_menu_item(ICON_NONE, TR("Remover"), -1, false, sel)) {
        rigid_ops_remove(s);
        undo_push(app, N_("Remover corpo rígido"));
    }
    igSeparator();
    if (ui_begin_menu(ICON_NONE, TR("Mudar forma"), sel)) {
        for (int k = 0; k < RB_SHAPE_COUNT; k++)
            if (ui_menu_item(ICON_NONE, TR(rigid_shape_name(k)), -1, false, true)) {
                rigid_ops_set_shape(s, k);
                undo_push(app, N_("Mudar forma"));
            }
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Calcular massa"), sel)) {
        density_menu(app);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Copiar do ativo"), -1, false, sel)) {
        rigid_ops_copy_from_active(s);
        undo_push(app, N_("Copiar do ativo"));
    }
    if (ui_menu_item(ICON_NONE, TR("Aplicar transformação"), -1, false, sel)) {
        int n = rigid_ops_apply_transform(s);
        undo_push(app, N_("Aplicar transformação"));
        app_set_status(app, TR("Transformação aplicada em %d objeto(s)"), n);
    }
    if (ui_menu_item(ICON_NONE, TR("Bake para keyframes"), -1, false, sel)) {
        int n = rigid_ops_bake_to_keys(s, s->rigid.frame_start, s->frame_end < s->rigid.frame_end ? s->frame_end : s->rigid.frame_end, 1);
        undo_push(app, N_("Bake para keyframes"));
        app_set_status(app, TR("Keyframes de %d objeto(s)"), n);
    }
    igSeparator();
    if (ui_begin_menu(ICON_RB_CONSTRAINT, TR("Conectar"), scene_selected_count(s) > 1)) {
        static const char* const pat[] = { N_("Selecionados ao ativo"), N_("Corrente pela distância") };
        for (int p = 0; p < 2; p++)
            if (ui_begin_menu(ICON_NONE, TR(pat[p]), true)) {
                for (int t = 0; t < RBC_TYPE_COUNT; t++)
                    if (ui_menu_item(ICON_NONE, TR(rigid_constraint_type_name(t)), -1, false, true)) {
                        int n = rigid_ops_connect(s, t, 0, p);
                        undo_push(app, N_("Conectar"));
                        app_set_status(app, TR("%d restrição(ões) criada(s)"), n);
                    }
                ui_end_menu();
            }
        ui_end_menu();
    }
    if (ui_menu_item(ICON_RB_CHAIN, TR("Corrente (entre selecionados ou na curva)"), -1, false, true)) add_chain_between(app);
    ui_end_menu();
}

// --- Presets and Quick Effects -------------------------------------------------------------------------------------------
static void preset_apply(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    int r = rigid_preset_build(s, p->index, s->cursor);
    if (r >= 0) {
        s->active = r;
        undo_push(app, p->name);
        app_set_status(app, TR("%s: aperte Espaço para tocar"), TR(p->name));
    }
}

static void quick_fall(App* app, const SimPreset* p) {
    (void)p;
    Scene* s = &app->scene;
    float lowest = 1e30f;
    vec3 c = v3(0, 0, 0);
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !object_has_mesh(o)) continue;
        vec3 lo, hi;
        object_world_bounds(s, o, &lo, &hi);
        lowest = lo.z < lowest ? lo.z : lowest;
        c = v3_add(c, v3_scale(v3_add(lo, hi), 0.5f));
        n++;
    }
    if (!n) return;
    rigid_ops_add(s, RB_ACTIVE);
    c = v3_scale(c, 1.0f / (float)n);
    int g = scene_add_primitive(s, PRIM_CUBE, v3(c.x, c.y, lowest - 1.0f - 0.5f));
    if (g >= 0) {
        s->objects[g].scale = v3(20, 20, 0.5f);
        scene_rename_object(s, g, "Ground");
        rigid_body_defaults(&s->objects[g].rigid, RB_PASSIVE);
        s->objects[g].rigid.shape = RB_SHAPE_BOX;
    }
    undo_push(app, N_("Cair com física"));
}

static void quick_glue(App* app, const SimPreset* p) {
    (void)p;
    Scene* s = &app->scene;
    rigid_ops_add(s, RB_ACTIVE);
    int count = s->rigid.constraint_count;
    rigid_ops_connect(s, RBC_FIXED, 0, 1);
    for (int k = count; k < s->rigid.constraint_count; k++) {
        s->rigid.constraints[k].breakable = true;
        s->rigid.constraints[k].breaking_threshold = 20.0f;
    }
    undo_push(app, N_("Colar com quebra"));
}

void ui_rigidbody_register(void) {
    SimPanel body = { "rigid", N_("Corpo rígido"), ICON_RB_BODY, 10, rp_available, rp_enabled, rp_toggle, rp_draw };
    app_sim_panel_register(&body);
    SimPanel con = { "rigid_constraint", N_("Restrição de corpo rígido"), ICON_RB_CONSTRAINT, 11, cp_available, cp_enabled, cp_toggle, cp_draw };
    app_sim_panel_register(&con);
    static const int icons[RIGID_PRESET_COUNT] = { ICON_RB_DOMINO, ICON_RB_BODY, ICON_RB_BALL, ICON_RB_WORLD, ICON_RB_CHAIN, ICON_RB_CHAIN };
    for (int p = 0; p < RIGID_PRESET_COUNT; p++) {
        SimPreset sp = { N_("Corpos rígidos"), rigid_preset_name(p), rigid_preset_hint(p), icons[p], false, preset_apply, p };
        app_sim_preset_register(&sp);
    }
    SimPreset fall = { N_("Corpos rígidos"), N_("Cair com física"), N_("Os selecionados viram corpos ativos sobre um chão passivo"),
                       ICON_RB_BODY, true, quick_fall, 0 };
    app_sim_preset_register(&fall);
    SimPreset glue = { N_("Corpos rígidos"), N_("Colar com quebra"),
                       N_("Os selecionados presos uns aos outros por restrições fixas que quebram com pancadas"), ICON_RB_CONSTRAINT, true,
                       quick_glue, 0 };
    app_sim_preset_register(&glue);
}

// --- Viewport overlays -----------------------------------------------------------------------------------------------
void ui_rigidbody_viewport(App* app, View3D* v, ImDrawList* dl) {
    Scene* s = &app->scene;
    if (!s->rigid.show_shapes && !s->rigid.show_contacts) return;
    float sc = app->ui_scale;
    if (s->rigid.show_shapes) {
        static vec3 seg[8192];
        for (int i = 0; i < s->object_count; i++) {
            if (s->objects[i].rigid.type == RB_NONE || !s->objects[i].visible) continue;
            int n = rigid_shape_lines(s, i, seg, 8192);
            ImU32 col = s->objects[i].rigid.type == RB_PASSIVE ? COL32(120, 200, 255, 170) : COL32(120, 255, 140, 200);
            for (int k = 0; k + 1 < n; k += 2) {
                float x0, y0, x1, y1;
                if (view3d_project(v, seg[k], &x0, &y0) && view3d_project(v, seg[k + 1], &x1, &y1))
                    ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), col, 1.2f * sc);
            }
        }
    }
    if (s->rigid.show_contacts) {
        static vec3 pts[16384], nrm[16384];
        int n = rigid_debug_contacts(s, pts, nrm, 16384);
        for (int k = 0; k < n; k++) {
            float x, y, x1, y1;
            if (!view3d_project(v, pts[k], &x, &y)) continue;
            ImDrawList_AddCircleFilled(dl, V2(x, y), 2.5f * sc, COL32(255, 210, 60, 230), 8);
            if (view3d_project(v, v3_add(pts[k], v3_scale(nrm[k], 0.15f)), &x1, &y1))
                ImDrawList_AddLine(dl, V2(x, y), V2(x1, y1), COL32(255, 120, 40, 220), 1.2f * sc);
        }
    }
}
