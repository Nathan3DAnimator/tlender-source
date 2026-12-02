// Properties > Modifiers: the stack of the active object (Blender's panels: a header with the name and the Edit Mode /
// Viewport / Render toggles, a menu with Apply, Duplicate, Copy, Copy to Selected and Move, and each type's settings),
// the shortcuts over a panel (Ctrl+A, Shift+D, Ctrl+X / Delete, Ctrl+C / Ctrl+V), Object > Boolean (Bool Tool and the
// drawn cut) and the drawn cut's overlay in the viewport.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "icons.h"
#include "deformer_ops.h"
#include "lattice_object.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "ui_granular.h"
#include "ui_grass.h"
#include "ui_rigphys.h"
#include "ui_burn.h"
#include "ui_geonodes.h"
#include "ui.h"

static bool s_edited; // a setting changed this frame (evaluate) / finished (undo)

static void changed(App* app, bool done) {
    mods_touch(&app->scene);
    app_evaluate(app);
    if (done) undo_push(app, N_("Modificador"));
}

static bool p_float(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    bool c = ui_prop_float(label, v, speed, lo, hi, fmt);
    if (c || ui_prop_edited()) changed(app, ui_prop_edited());
    return c;
}
static bool p_int(App* app, const char* label, int* v, float speed, int lo, int hi) {
    bool c = ui_prop_int(label, v, speed, lo, hi, "%d");
    if (c || ui_prop_edited()) changed(app, ui_prop_edited());
    return c;
}
static bool p_check(App* app, const char* label, bool* v) {
    bool c = ui_prop_check(label, v);
    if (c) changed(app, true);
    return c;
}
static bool p_combo(App* app, const char* label, uint8_t* v, const char* const* items, int n) {
    const char* items_tr[16];
    for (int i = 0; i < n && i < 16; i++) items_tr[i] = TR(items[i]);
    int x = *v;
    ui_ap_alias(&x, v, 0); // the byte is the animatable property (ui_animprop.c)
    bool c = ui_prop_combo(label, &x, items_tr, n);
    if (c) {
        *v = (uint8_t)x;
        changed(app, true);
    }
    return c;
}
// Three toggles on one row (X Y Z), Blender's axis buttons
static void p_axes(App* app, const char* label, uint8_t* bits) {
    ui_prop_label(label);
    static const char* const names[3] = { "X", "Y", "Z" };
    float w = (igGetContentRegionAvail().x - 2 * igGetStyle()->ItemSpacing.x) / 3.0f;
    for (int k = 0; k < 3; k++) {
        if (k) igSameLine(0, -1);
        bool on = (*bits >> k) & 1;
        char id[48];
        snprintf(id, sizeof id, "%s##%s%d", names[k], label, k);
        if (on) igPushStyleColor_U32(ImGuiCol_Button, igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f));
        if (!on) ui_ap_pre(bits, 1u << k); // an axis bit is animatable (use_axis[k]...): its state's color when off
        else ui_ap_no_colors_next(), ui_ap_pre(bits, 1u << k);
        bool pressed = igButton(id, V2(w, 0));
        ui_ap_post(bits, 1u << k, 1, false);
        if (pressed) {
            *bits ^= (uint8_t)(1 << k);
            changed(app, true);
        }
        if (on) igPopStyleColor(1);
    }
}

// An object field: the objects that fit (meshes, or any for frames), "(nenhum)" first
static void p_object(App* app, const char* label, int* idx, int self, bool meshes_only) {
    Scene* s = &app->scene;
    ui_prop_label(label);
    const char* name = *idx >= 0 && *idx < s->object_count ? s->objects[*idx].name : TR("(nenhum)");
    char id[64];
    snprintf(id, sizeof id, "##obj%s", label);
    igSetNextItemWidth(-1);
    if (!igBeginCombo(id, name, 0)) return;
    if (igSelectable_Bool(TR("(nenhum)"), *idx < 0, 0, V2(0, 0)) && *idx >= 0) {
        *idx = -1;
        changed(app, true);
    }
    for (int i = 0; i < s->object_count; i++) {
        if (i == self || (meshes_only && s->objects[i].type != OBJ_MESH)) continue;
        igPushID_Int(i);
        if (igSelectable_Bool(s->objects[i].name, *idx == i, 0, V2(0, 0)) && *idx != i) {
            *idx = i;
            changed(app, true);
        }
        igPopID();
    }
    igEndCombo();
}

// A vertex group field: the groups of the object's mesh ("" none) and an inverting toggle beside it
static void p_vgroup(App* app, const char* label, char* name, int self, bool* invert) {
    Scene* s = &app->scene;
    const Object* o = &s->objects[self];
    const Mesh* m = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
    ui_prop_label(label);
    char id[64];
    snprintf(id, sizeof id, "##vg%s", label);
    float bw = invert ? igGetFrameHeight() + igGetStyle()->ItemSpacing.x : 0.0f;
    igSetNextItemWidth(-1 - bw);
    if (igBeginCombo(id, name[0] ? name : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !name[0], 0, V2(0, 0)) && name[0]) {
            name[0] = '\0';
            changed(app, true);
        }
        for (int g = 0; m && g < m->vgroup_count; g++) {
            igPushID_Int(g);
            if (igSelectable_Bool(m->vgroups[g].name, strcmp(name, m->vgroups[g].name) == 0, 0, V2(0, 0))) {
                snprintf(name, TL_MOD_NAME_LEN, "%s", m->vgroups[g].name);
                changed(app, true);
            }
            igPopID();
        }
        igEndCombo();
    }
    if (invert) {
        igSameLine(0, -1);
        snprintf(id, sizeof id, "<->##inv%s", label);
        bool on = *invert;
        if (on) igPushStyleColor_U32(ImGuiCol_Button, igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f));
        if (igButton(id, V2(igGetFrameHeight(), 0))) {
            *invert = !*invert;
            changed(app, true);
        }
        if (on) igPopStyleColor(1);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Inverter o grupo de vértices"));
    }
}

// Bind / Unbind of Surface Deform and Mesh Deform (Blender's button): bound, the stage follows the target
static void p_bind(App* app, bool* bound, bool have_target) {
    igBeginDisabled(!have_target && !*bound);
    if (igButton(*bound ? TR("Desfazer o vínculo") : TR("Vincular ao alvo"), V2(-1, 0))) {
        *bound = !*bound;
        changed(app, true);
    }
    igEndDisabled();
}

// The handle of a Cluster / Soft Mod (plan item I21): the object field (picking one binds it as it is), a button that
// makes an Empty where the modifier acts, and the bind again. Returns false when the stack changed (stop drawing).
static bool p_handle(App* app, Modifier* md, int* object, bool bound) {
    Scene* s = &app->scene;
    int index = (int)(md - s->mods.items), before = *object;
    p_object(app, TR("Alça"), object, md->object, false);
    if (*object != before && *object >= 0) {
        deformer_bind_handle(s, index, true);
        changed(app, true);
    }
    if (*object < 0) {
        if (igButton(TR("Criar alça"), V2(-1, 0))) {
            if (deformer_handle_add(s, index) >= 0) changed(app, true);
            return false;
        }
        igTextDisabled("%s", TR("Sem alça o modificador não faz nada."));
    } else {
        if (igButton(bound ? TR("Vincular de novo como está") : TR("Vincular a alça"), V2(-1, 0))) {
            deformer_bind_handle(s, index, false);
            changed(app, true);
        }
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("A posição atual da alça passa a ser o repouso: a malha volta à forma de entrada"));
    }
    return true;
}

static void settings(App* app, Modifier* md) {
    Scene* s = &app->scene;
    int self = md->object;
    switch (md->type) {
    case MOD_MASK: {
        MaskSettings* m = &md->mask;
        static const char* const modes[2] = { N_("Grupo de vértices"), N_("Armature") };
        p_combo(app, TR("Modo##mask"), &m->mode, modes, 2);
        if (m->mode == MASK_VGROUP) {
            p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert);
        } else {
            ui_prop_label(TR("Armature"));
            const char* name = m->armature >= 0 && m->armature < s->object_count ? s->objects[m->armature].name : TR("(nenhum)");
            igSetNextItemWidth(-1);
            if (igBeginCombo("##maskarm", name, 0)) {
                for (int i = 0; i < s->object_count; i++) {
                    if (s->objects[i].type != OBJ_ARMATURE) continue;
                    igPushID_Int(i);
                    if (igSelectable_Bool(s->objects[i].name, m->armature == i, 0, V2(0, 0))) {
                        m->armature = i;
                        changed(app, true);
                    }
                    igPopID();
                }
                igEndCombo();
            }
            p_check(app, TR("Inverter##maskinv"), &m->invert);
            igTextDisabled("%s", TR("Mostra os grupos dos ossos selecionados no Modo Pose."));
        }
        p_float(app, TR("Limiar##mask"), &m->threshold, 0.01f, 0.0f, 1.0f, "%.3f");
        break;
    }
    case MOD_SURFACE_DEFORM: {
        SurfaceDeformSettings* m = &md->sdef;
        igBeginDisabled(m->bound);
        p_object(app, TR("Alvo"), &m->target, self, true);
        igEndDisabled();
        p_float(app, TR("Decaimento"), &m->falloff, 0.05f, 0.1f, 16.0f, "%.2f");
        p_float(app, TR("Força"), &m->strength, 0.01f, -100.0f, 100.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        p_bind(app, &m->bound, m->target >= 0);
        if (!m->bound) igTextDisabled("%s", TR("Vincule com o alvo na pose de descanso."));
        break;
    }
    case MOD_DECIMATE: {
        DecimateSettings* m = &md->decimate;
        static const char* const modes[3] = { N_("Colapso"), N_("Desfazer subdivisão"), N_("Planar") };
        p_combo(app, TR("Modo##decim"), &m->mode, modes, 3);
        if (m->mode == DECIM_COLLAPSE) {
            p_float(app, TR("Proporção"), &m->ratio, 0.005f, 0.0f, 1.0f, "%.4f");
            p_check(app, TR("Triangular##decim"), &m->triangulate);
        } else if (m->mode == DECIM_UNSUBDIV) {
            p_int(app, TR("Iterações##decim"), &m->iterations, 0.1f, 0, 32);
            igTextDisabled("%s", TR("Duas iterações desfazem um nível de subdivisão."));
        } else {
            float deg = m->angle_limit * 180.0f / TL_PI;
            if (p_float(app, TR("Limite de ângulo"), &deg, 0.5f, 0.0f, 180.0f, "%.1f°")) {
                m->angle_limit = deg * TL_PI / 180.0f;
                changed(app, false);
            }
            p_check(app, TR("Todas as bordas"), &m->dissolve_boundaries);
        }
        const Mesh* em = object_eval_mesh(s, &s->objects[self]);
        if (em) igTextDisabled(TR("Faces: %u"), em->face_count);
        break;
    }
    case MOD_REMESH: {
        RemeshSettings* m = &md->remesh;
        // Blender's order: Blocks, Smooth, Sharp, Voxel. Sharp is not offered (a file's Sharp is evaluated as Smooth).
        static const char* const modes[3] = { N_("Blocos"), N_("Suave##remesh"), N_("Voxel") };
        uint8_t pick = m->mode == REMESH_VOXEL ? 2 : m->mode == REMESH_BLOCKS ? 0 : 1;
        if (p_combo(app, TR("Modo##remesh"), &pick, modes, 3)) {
            m->mode = pick == 2 ? REMESH_VOXEL : pick == 0 ? REMESH_BLOCKS : REMESH_SMOOTH;
            changed(app, true);
        }
        if (m->mode == REMESH_VOXEL) {
            p_float(app, TR("Tamanho do voxel"), &m->voxel_size, 0.005f, 0.001f, 1000.0f, "%.4f m");
        } else {
            p_int(app, TR("Profundidade da octree"), &m->octree_depth, 0.1f, 1, 8);
            p_float(app, TR("Escala##remesh"), &m->scale, 0.005f, 0.01f, 0.99f, "%.3f");
            p_check(app, TR("Remover partes soltas"), &m->remove_disconnected);
            if (m->remove_disconnected) p_float(app, TR("Limiar##remesh"), &m->threshold, 0.01f, 0.0f, 1.0f, "%.3f");
        }
        p_check(app, TR("Sombreamento suave##remesh"), &m->smooth_shade);
        break;
    }
    case MOD_SHRINKWRAP: {
        ShrinkwrapSettings* m = &md->shrinkwrap;
        static const char* const methods[3] = { N_("Ponto mais próximo da superfície"), N_("Projetar"), N_("Vértice mais próximo") };
        static const char* const snaps[5] = { N_("Na superfície"), N_("Dentro"), N_("Fora"), N_("Fora da superfície"), N_("Acima da superfície") };
        static const char* const culls[3] = { N_("Desligado##cull"), N_("Frente"), N_("Trás") };
        p_combo(app, TR("Método de envolver"), &m->method, methods, 3);
        if (m->method != SHRINK_NEAREST_VERTEX) p_combo(app, TR("Modo de encaixe"), &m->mode, snaps, 5);
        p_object(app, TR("Alvo"), &m->target, self, true);
        p_float(app, TR("Deslocamento##shrink"), &m->offset, 0.005f, -1e5f, 1e5f, "%.4f m");
        if (m->method == SHRINK_PROJECT) {
            p_float(app, TR("Limite"), &m->project_limit, 0.01f, 0.0f, 1e5f, "%.3f m");
            p_axes(app, TR("Eixo"), &m->project_axis);
            p_check(app, TR("Negativo"), &m->negative);
            p_check(app, TR("Positivo"), &m->positive);
            p_combo(app, TR("Descartar faces"), &m->cull, culls, 3);
            if (!(m->project_axis & 7)) igTextDisabled("%s", TR("Sem eixo marcado: projeta pela normal de cada vértice."));
        }
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        break;
    }
    case MOD_LATTICE: {
        LatticeSettings* m = &md->lattice;
        p_object(app, TR("Objeto##latobj"), &m->object, self, true);
        Object* lo = m->object >= 0 && m->object < s->object_count ? &s->objects[m->object] : NULL;
        if (!lo) {
            if (igButton(TR("Criar lattice em volta do objeto"), V2(-1, 0))) {
                int li = lattice_object_add_around(s, self);
                md = NULL; // the stack may have moved
                if (li >= 0) {
                    for (int i = 0; i < s->mods.count; i++)
                        if (&s->mods.items[i].lattice == m) s->mods.items[i].lattice.object = li;
                    scene_select_only(s, self);
                    s->active = self;
                    changed(app, true);
                }
                break;
            }
        } else if (!object_is_lattice(lo)) {
            igTextDisabled("%s", TR("Escolha um objeto Lattice (Adicionar > Lattice)."));
        } else {
            int res[3] = { lo->lattice_u, lo->lattice_v, lo->lattice_w };
            static const char* const axes[3] = { N_("Resolução U"), N_("Resolução V"), N_("Resolução W") };
            for (int k = 0; k < 3; k++) {
                int v = res[k];
                if (ui_prop_int(TR(axes[k]), &v, 0.05f, 1, LATTICE_MAX_POINTS, "%d") && v != res[k]) {
                    res[k] = v;
                    if (lattice_object_resize(s, m->object, res[0], res[1], res[2])) changed(app, false);
                }
                if (ui_prop_edited()) changed(app, true);
            }
            static const char* const interps[3] = { N_("Linear"), N_("Cardinal"), N_("B-Spline") };
            uint8_t it = lo->lattice_interp & 3;
            if (p_combo(app, TR("Interpolação##lat"), &it, interps, 3)) {
                lo->lattice_interp = (uint8_t)(it | (it << 2) | (it << 4));
                changed(app, true);
            }
            if (!lattice_object_valid(s, lo)) igTextDisabled("%s", TR("A gaiola perdeu pontos: mude a resolução para refazê-la."));
            else igTextDisabled("%s", TR("Mova os pontos da gaiola no Modo Edição do objeto Lattice."));
        }
        p_float(app, TR("Força"), &m->strength, 0.01f, -100.0f, 100.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        break;
    }
    case MOD_CLUSTER: {
        ClusterSettings* m = &md->cluster;
        if (!p_handle(app, md, &m->object, m->bound)) break;
        p_float(app, TR("Envelope"), &m->envelope, 0.005f, 0.0f, 1.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        igTextDisabled("%s", TR("Mova, gire ou escale a alça: os vértices do grupo seguem pelo peso."));
        break;
    }
    case MOD_SOFT_MOD: {
        SoftModSettings* m = &md->softmod;
        static const char* const curves[6] = { N_("Suave"), N_("Linear"), N_("Esfera"), N_("Raiz"), N_("Agudo"), N_("Constante") };
        if (!p_handle(app, md, &m->object, m->bound)) break;
        if (ui_prop_vec3(TR("Centro da atenuação"), &m->center.x, 0.01f, "%.3f m", 0) || ui_prop_edited()) changed(app, ui_prop_edited());
        p_float(app, TR("Raio da atenuação"), &m->radius, 0.01f, 0.0f, 1e5f, "%.3f m");
        p_combo(app, TR("Curva da atenuação"), &m->falloff, curves, 6);
        p_float(app, TR("Envelope"), &m->envelope, 0.005f, 0.0f, 1.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        break;
    }
    case MOD_DELTA_MUSH: {
        DeltaMushSettings* m = &md->deltamush;
        p_int(app, TR("Iterações de suavização"), &m->iterations, 0.1f, 0, 200);
        p_float(app, TR("Passo da suavização"), &m->smooth, 0.005f, 0.0f, 1.0f, "%.3f");
        p_float(app, TR("Detalhe devolvido"), &m->displacement, 0.005f, 0.0f, 2.0f, "%.3f");
        p_check(app, TR("Fixar os vértices de borda"), &m->pin_border);
        p_float(app, TR("Envelope"), &m->envelope, 0.005f, 0.0f, 1.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        igTextDisabled("%s", TR("Ponha depois do Armature. Precisa dos mesmos vértices da malha do objeto (nada que crie vértices antes dele)."));
        break;
    }
    case MOD_GEOMETRY_NODES: ui_geonodes_modifier_panel(app, md); break; // M2a
    case MOD_SPLINE_WRAP: { // I28
        SplineWrapSettings* m = &md->splinewrap;
        static const char* const axes[3] = { "X", "Y", "Z" };
        igPushID_Str("sw");
        p_object(app, TR("Curva"), &m->object, self, false);
        if (m->object >= 0 && !(m->object < s->object_count && s->objects[m->object].type == OBJ_CURVE)) igTextDisabled("%s", TR("Escolha um objeto de curva."));
        p_combo(app, TR("Eixo que segue a curva"), &m->axis, axes, 3);
        p_check(app, TR("Manter o comprimento"), &m->keep_length);
        p_float(app, TR("Deslocamento na curva"), &m->offset, 0.005f, -10.0f, 10.0f, "%.3f");
        if (!m->keep_length) {
            p_float(app, TR("De"), &m->from, 0.005f, 0.0f, 1.0f, "%.3f");
            p_float(app, TR("Até"), &m->to, 0.005f, 0.0f, 1.0f, "%.3f");
        }
        p_float(app, TR("Envelope"), &m->envelope, 0.005f, 0.0f, 1.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        igPopID();
        break;
    }
    case MOD_WIRE: {
        WireSettings* m = &md->wire;
        static const char* const curves[6] = { N_("Suave"), N_("Linear"), N_("Esfera"), N_("Raiz"), N_("Agudo"), N_("Constante") };
        int index = (int)(md - s->mods.items);
        p_object(app, TR("Curva##wireobj"), &m->object, self, false);
        p_object(app, TR("Curva base"), &m->base, self, false);
        bool is_curve = m->object >= 0 && m->object < s->object_count && s->objects[m->object].type == OBJ_CURVE;
        if (m->object >= 0 && !is_curve) igTextDisabled("%s", TR("Escolha um objeto de curva."));
        if (is_curve && m->base < 0) {
            if (igButton(TR("Criar curva base"), V2(-1, 0))) {
                if (deformer_wire_base_add(s, index) >= 0) changed(app, true);
                break;
            }
            igTextDisabled("%s", TR("A curva base guarda a forma da curva em repouso; depois edite ou mova a curva."));
        } else if (is_curve && !deformer_wire_valid(s, index)) {
            igTextDisabled("%s", TR("A curva e a curva base precisam ter as mesmas splines e os mesmos pontos."));
        }
        p_float(app, TR("Distância de atenuação"), &m->dropoff, 0.01f, 0.0f, 1e5f, "%.3f m");
        p_combo(app, TR("Curva da atenuação"), &m->falloff, curves, 6);
        p_float(app, TR("Escala##wire"), &m->scale, 0.01f, 0.0f, 100.0f, "%.3f");
        p_float(app, TR("Rotação##wire"), &m->rotation, 0.005f, 0.0f, 1.0f, "%.3f");
        p_float(app, TR("Envelope"), &m->envelope, 0.005f, 0.0f, 1.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        break;
    }
    case MOD_PROXIMITY_WRAP: {
        ProxWrapSettings* m = &md->proxwrap;
        static const char* const modes[3] = { N_("Manter a distância"), N_("Encostar"), N_("Rígido por peça") };
        static const char* const curves[6] = { N_("Suave"), N_("Linear"), N_("Esfera"), N_("Raiz"), N_("Agudo"), N_("Constante") };
        int index = (int)(md - s->mods.items), before = m->target;
        p_object(app, TR("Malha condutora"), &m->target, self, true);
        if (m->target != before && m->target >= 0) {
            deformer_bind_target(s, index);
            changed(app, true);
        }
        if (m->target >= 0) {
            if (igButton(m->bound ? TR("Vincular de novo como está") : TR("Vincular ao alvo"), V2(-1, 0))) {
                deformer_bind_target(s, index);
                changed(app, true);
            }
        }
        p_combo(app, TR("Modo##pwrap"), &m->mode, modes, 3);
        p_float(app, TR("Distância de atenuação"), &m->falloff, 0.01f, 0.0f, 1e5f, "%.3f m");
        if (m->falloff > 0.0f) p_combo(app, TR("Curva da atenuação"), &m->falloff_curve, curves, 6);
        else igTextDisabled("%s", TR("Distância 0: a malha inteira segue a condutora."));
        if (m->mode != PWRAP_RIGID) p_int(app, TR("Iterações de suavização"), &m->smooth, 0.1f, 0, 100);
        p_float(app, TR("Envelope"), &m->envelope, 0.005f, 0.0f, 1.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        igTextDisabled("%s", TR("A condutora precisa manter os vértices da própria malha (Armature, shape keys e deformadores servem)."));
        break;
    }
    case MOD_NONLINEAR: {
        NonlinearSettings* m = &md->nonlinear;
        static const char* const modes[6] = { N_("Curvar"), N_("Torcer"), N_("Afunilar"), N_("Esmagar e esticar"), N_("Senoide"), N_("Onda") };
        static const char* const axes[3] = { "X", "Y", "Z" };
        p_combo(app, TR("Modo##nonlin"), &m->mode, modes, 6);
        p_combo(app, TR("Eixo##nonlin"), &m->axis, axes, 3);
        p_object(app, TR("Alça"), &m->object, self, false);
        if (m->mode == NONLIN_WAVE) {
            p_float(app, TR("Raio mínimo"), &m->low, 0.01f, 0.0f, 1e5f, "%.3f m");
            p_float(app, TR("Raio máximo"), &m->high, 0.01f, 0.0f, 1e5f, "%.3f m");
        } else {
            p_float(app, TR("Limite inferior"), &m->low, 0.01f, -1e5f, 1e5f, "%.3f m");
            p_float(app, TR("Limite superior"), &m->high, 0.01f, -1e5f, 1e5f, "%.3f m");
        }
        switch (m->mode) {
        case NONLIN_BEND: {
            float deg = m->curvature * 180.0f / TL_PI;
            if (p_float(app, TR("Curvatura"), &deg, 1.0f, -3600.0f, 3600.0f, "%.1f°")) m->curvature = deg * TL_PI / 180.0f;
            break;
        }
        case NONLIN_TWIST: {
            float a0 = m->start_angle * 180.0f / TL_PI, a1 = m->end_angle * 180.0f / TL_PI;
            if (p_float(app, TR("Ângulo inicial"), &a0, 1.0f, -1e5f, 1e5f, "%.1f°")) m->start_angle = a0 * TL_PI / 180.0f;
            if (p_float(app, TR("Ângulo final"), &a1, 1.0f, -1e5f, 1e5f, "%.1f°")) m->end_angle = a1 * TL_PI / 180.0f;
            break;
        }
        case NONLIN_FLARE:
            p_float(app, TR("Abertura inicial (1º eixo)"), &m->start_flare_b, 0.01f, -100.0f, 100.0f, "%.3f");
            p_float(app, TR("Abertura inicial (2º eixo)"), &m->start_flare_c, 0.01f, -100.0f, 100.0f, "%.3f");
            p_float(app, TR("Abertura final (1º eixo)"), &m->end_flare_b, 0.01f, -100.0f, 100.0f, "%.3f");
            p_float(app, TR("Abertura final (2º eixo)"), &m->end_flare_c, 0.01f, -100.0f, 100.0f, "%.3f");
            p_float(app, TR("Curva##nonlin"), &m->curve, 0.01f, -100.0f, 100.0f, "%.3f");
            break;
        case NONLIN_SQUASH:
            p_float(app, TR("Fator##nonlin"), &m->factor, 0.01f, -100.0f, 100.0f, "%.3f");
            p_float(app, TR("Expansão"), &m->expand, 0.01f, 0.0f, 10.0f, "%.3f");
            p_float(app, TR("Posição da expansão máxima"), &m->max_expand_pos, 0.005f, 0.01f, 0.99f, "%.3f");
            break;
        default:
            p_float(app, TR("Amplitude"), &m->amplitude, 0.005f, -1e5f, 1e5f, "%.3f m");
            p_float(app, TR("Comprimento de onda"), &m->wavelength, 0.01f, 0.001f, 1e5f, "%.3f m");
            p_float(app, TR("Fase##nonlin"), &m->offset, 0.005f, -1e5f, 1e5f, "%.3f");
            p_float(app, TR("Atenuação##nonlin"), &m->dropoff, 0.005f, -1.0f, 1.0f, "%.3f");
            break;
        }
        p_float(app, TR("Envelope"), &m->envelope, 0.005f, 0.0f, 1.0f, "%.3f");
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        igTextDisabled("%s", TR("Os limites e o eixo são medidos na alça (sem alça: nos eixos do objeto)."));
        break;
    }
    case MOD_MESH_DEFORM: {
        MeshDeformSettings* m = &md->mdef;
        igBeginDisabled(m->bound);
        p_object(app, TR("Objeto##mdefobj"), &m->object, self, true);
        igEndDisabled();
        p_vgroup(app, TR("Grupo de vértices"), m->vgroup, self, &m->invert_vgroup);
        p_bind(app, &m->bound, m->object >= 0);
        igTextDisabled("%s", TR("A gaiola deve ser uma malha fechada em volta do objeto."));
        break;
    }
    case MOD_MIRROR: {
        MirrorSettings* m = &md->mirror;
        p_axes(app, TR("Eixo"), &m->axis);
        p_axes(app, TR("Bisseccionar"), &m->bisect);
        p_axes(app, TR("Inverter"), &m->flip);
        p_object(app, TR("Objeto espelho"), &m->object, self, false);
        p_check(app, TR("Recorte"), &m->clip);
        p_check(app, TR("Juntar"), &m->merge);
        if (m->merge) p_float(app, TR("Distância##mirmerge"), &m->merge_dist, 0.0001f, 0.0f, 10.0f, "%.4f m");
        if (m->bisect) p_float(app, TR("Distância do corte"), &m->bisect_dist, 0.0001f, 0.0f, 10.0f, "%.4f m");
        p_check(app, TR("Grupos de vértices"), &m->vgroups);
        p_check(app, TR("Espelhar U"), &m->mirror_u);
        p_check(app, TR("Espelhar V"), &m->mirror_v);
        break;
    }
    case MOD_BEVEL: {
        BevelSettings* b = &md->bevel;
        static const char* const types[5] = { N_("Deslocamento"), N_("Largura"), N_("Profundidade"), N_("Porcentagem"),
                                              N_("Absoluto") };
        static const char* const limits[3] = { N_("Nenhum"), N_("Ângulo"), N_("Peso") };
        p_combo(app, TR("Tipo de largura"), &b->offset_type, types, 5);
        p_float(app, b->offset_type == BEVEL_PERCENT ? TR("Porcentagem##bevw") : TR("Quantidade"), &b->width, 0.001f, 0.0f,
                b->offset_type == BEVEL_PERCENT ? 100.0f : 1e6f, b->offset_type == BEVEL_PERCENT ? "%.1f%%" : "%.4f m");
        ui_next_hard_range(1, 1000); // Blender: 1..1000 (the slider to 100)
        p_int(app, TR("Segmentos"), &b->segments, 0.1f, 1, 100);
        p_combo(app, TR("Limite"), &b->limit, limits, 3);
        if (b->limit == BEVEL_LIMIT_ANGLE) {
            float deg = b->angle * 180.0f / TL_PI;
            if (p_float(app, TR("Ângulo##bevang"), &deg, 0.5f, 0.0f, 180.0f, "%.1f°")) b->angle = deg * TL_PI / 180.0f;
        }
        if (ui_prop_slider_float(TR("Perfil"), &b->profile, 0.0f, 1.0f, "%.3f") || ui_prop_edited()) changed(app, ui_prop_edited());
        p_check(app, TR("Evitar sobreposição"), &b->clamp);
        p_check(app, TR("Quad Chamfer (só quads)"), &b->quad);
        if (b->quad) {
            float curv = 1.0f - b->flat;
            if (ui_prop_slider_float(TR("Curvatura"), &curv, 0.0f, 1.0f, "%.2f") || ui_prop_edited()) {
                b->flat = 1.0f - curv;
                changed(app, ui_prop_edited());
            }
        }
        p_check(app, TR("Endurecer normais"), &b->harden);
        p_check(app, TR("Marcar seam"), &b->mark_seam);
        p_check(app, TR("Marcar aresta viva"), &b->mark_sharp);
        ui_next_limits(UI_HARD_RANGE); // a material slot
        p_int(app, TR("Material##bevmat"), &b->material, 0.1f, -1, TL_MAX_SLOTS - 1);
        if (b->limit == BEVEL_LIMIT_WEIGHT) igTextDisabled("%s", TR("Peso das arestas: Modo Edição > Ctrl+E > Peso do bevel."));
        break;
    }
    case MOD_BOOLEAN: {
        BooleanSettings* b = &md->boolean;
        static const char* const ops[3] = { N_("Interseção"), N_("União"), N_("Diferença") };
        static const char* const solvers[2] = { N_("Rápido"), N_("Exato") };
        // Blender's row of three buttons
        ui_prop_label(TR("Operação"));
        float w = (igGetContentRegionAvail().x - 2 * igGetStyle()->ItemSpacing.x) / 3.0f;
        static const int order[3] = { BOOL_INTERSECT, BOOL_UNION, BOOL_DIFFERENCE };
        for (int k = 0; k < 3; k++) {
            if (k) igSameLine(0, -1);
            bool on = b->op == order[k];
            if (on) igPushStyleColor_U32(ImGuiCol_Button, igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f));
            if (igButton(TR(ops[order[k]]), V2(w, 0))) {
                b->op = (uint8_t)order[k];
                changed(app, true);
            }
            if (on) igPopStyleColor(1);
        }
        p_object(app, TR("Objeto"), &b->object, self, true);
        p_combo(app, TR("Resolvedor"), &b->solver, solvers, 2);
        if (b->solver == BOOL_FAST) p_float(app, TR("Limiar de sobreposição"), &b->double_threshold, 1e-7f, 0.0f, 1.0f, "%.7f");
        // I27: the seam beveled right after the cut
        igSeparatorText(TR("Smart Bevel"));
        p_float(app, TR("Largura do chanfro"), &b->bevel_width, 0.001f, 0.0f, 100.0f, "%.3f m");
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Chanfra as arestas onde o corte encontra o objeto (0: desligado)"));
        if (b->bevel_width > 0.0f) {
            p_int(app, TR("Segmentos##sbevel"), &b->bevel_segments, 0.1f, 1, 100);
            p_float(app, TR("Perfil##sbevel"), &b->bevel_profile, 0.01f, 0.0f, 1.0f, "%.3f");
            p_check(app, TR("Endurecer normais##sbevel"), &b->bevel_harden);
        }
        if (b->object < 0) igTextColored(V4(1, 0.6f, 0.3f, 1), "%s", TR("Escolha o objeto que corta."));
        else if (b->object < s->object_count) {
            Object* c = &s->objects[b->object];
            bool wire = c->display_type == DISPLAY_WIRE;
            if (ui_prop_check(TR("Cortador em aramado"), &wire)) {
                c->display_type = wire ? DISPLAY_WIRE : DISPLAY_SOLID;
                c->hide_render = wire;
                undo_push(app, N_("Exibição do cortador"));
            }
        }
        break;
    }
    case MOD_SOLIDIFY: {
        SolidifySettings* m = &md->solidify;
        p_float(app, TR("Espessura"), &m->thickness, 0.001f, -1e6f, 1e6f, "%.4f m");
        if (ui_prop_slider_float(TR("Deslocamento##solofs"), &m->offset, -1.0f, 1.0f, "%.3f") || ui_prop_edited())
            changed(app, ui_prop_edited());
        p_check(app, TR("Espessura uniforme"), &m->even);
        p_check(app, TR("Borda"), &m->rim);
        p_check(app, TR("Só a borda"), &m->rim_only);
        p_check(app, TR("Inverter normais"), &m->flip);
        p_int(app, TR("Deslocamento de material"), &m->material_offset, 0.1f, -32, 32);
        break;
    }
    case MOD_ARRAY: {
        ArraySettings* a = &md->array;
        static const char* const fits[3] = { N_("Contagem fixa"), N_("Comprimento"), N_("Ajustar à curva") };
        p_combo(app, TR("Tipo de ajuste"), &a->fit, fits, 3);
        if (a->fit == ARRAY_FIT_COUNT) {
            ui_next_limits(UI_HARD_RANGE); // mod_simple.c makes at most 100000 copies (memory)
            p_int(app, TR("Contagem"), &a->count, 0.1f, 1, 100000);
        } else if (a->fit == ARRAY_FIT_CURVE) {
            p_object(app, TR("Curva"), &a->curve, md->object, false);
        } else {
            p_float(app, TR("Comprimento##arrlen"), &a->length, 0.01f, 0.0f, 1e6f, "%.3f m");
        }
        p_check(app, TR("Deslocamento relativo"), &a->use_relative);
        if (a->use_relative && (ui_prop_vec3(TR("Fator##arrrel"), &a->relative.x, 0.01f, "%.3f", 0) || ui_prop_edited()))
            changed(app, ui_prop_edited());
        p_check(app, TR("Deslocamento constante"), &a->use_constant);
        if (a->use_constant && (ui_prop_vec3(TR("Distância##arrcon"), &a->constant.x, 0.01f, "%.3f m", 0) || ui_prop_edited()))
            changed(app, ui_prop_edited());
        p_check(app, TR("Deslocamento por objeto"), &a->use_object);
        if (a->use_object) p_object(app, TR("Objeto##arrobj"), &a->offset_object, self, false);
        p_check(app, TR("Juntar"), &a->merge);
        if (a->merge) {
            p_check(app, TR("Primeiro e último"), &a->merge_first_last);
            p_float(app, TR("Distância##arrmerge"), &a->merge_dist, 0.001f, 0.0f, 10.0f, "%.4f m");
        }
        p_object(app, TR("Tampa do início"), &a->start_cap, self, true);
        p_object(app, TR("Tampa do fim"), &a->end_cap, self, true);
        break;
    }
    case MOD_SUBSURF: {
        SubsurfSettings* m = &md->subsurf;
        static const char* const types[2] = { N_("Catmull-Clark"), N_("Simples") };
        uint8_t simple = m->simple;
        if (p_combo(app, TR("Tipo"), &simple, types, 2)) m->simple = simple != 0;
        ui_next_hard_range(0, SUBSURF_MAX_LEVELS); // Blender: the slider to 6, typed to 11
        p_int(app, TR("Níveis na viewport"), &m->levels, 0.05f, 0, 6);
        ui_next_hard_range(0, SUBSURF_MAX_LEVELS);
        p_int(app, TR("Níveis no render"), &m->render_levels, 0.05f, 0, 6);
        static const char* const uvs[4] = { N_("Nenhuma"), N_("Manter cantos"), N_("Manter bordas"), N_("Tudo") };
        static const char* const bnd[2] = { N_("Tudo"), N_("Manter cantos") };
        p_combo(app, TR("Suavizar UVs"), &m->uv_smooth, uvs, 4);
        p_combo(app, TR("Suavizar a borda"), &m->boundary, bnd, 2);
        p_check(app, TR("Usar vincos"), &m->creases);
        p_check(app, TR("Superfície limite"), &m->limit_surface);
        igTextDisabled("%s", TR("Vincos: Modo Edição > Ctrl+E > Vinco."));
        break;
    }
    case MOD_WELD: {
        WeldSettings* w = &md->weld;
        static const char* const modes[2] = { N_("Todos"), N_("Ligados") };
        p_combo(app, TR("Modo"), &w->mode, modes, 2);
        p_float(app, TR("Distância##weld"), &w->distance, 0.0001f, 0.0f, 10.0f, "%.4f m");
        if (w->mode == WELD_CONNECTED) p_check(app, TR("Só arestas soltas"), &w->loose_edges);
        break;
    }
    case MOD_EDGE_SPLIT: {
        EdgeSplitSettings* m = &md->esplit;
        p_check(app, TR("Ângulo das arestas"), &m->use_angle);
        if (m->use_angle) {
            float deg = m->angle * 180.0f / TL_PI;
            if (p_float(app, TR("Ângulo##esplit"), &deg, 0.5f, 0.0f, 180.0f, "%.1f°")) m->angle = deg * TL_PI / 180.0f;
        }
        p_check(app, TR("Arestas afiadas"), &m->use_sharp);
        break;
    }
    case MOD_TRIANGULATE: {
        TriangulateSettings* t = &md->tri;
        static const char* const quads[5] = { N_("Beleza"), N_("Fixo"), N_("Fixo alternado"), N_("Diagonal mais curta"),
                                              N_("Diagonal mais longa") };
        static const char* const ngons[2] = { N_("Beleza"), N_("Recorte") };
        p_combo(app, TR("Quadriláteros"), &t->quad_method, quads, 5);
        p_combo(app, TR("Polígonos"), &t->ngon_method, ngons, 2);
        p_int(app, TR("Vértices mínimos"), &t->min_vertices, 0.1f, 4, 1000);
        break;
    }
    case MOD_SCREW: {
        ScrewSettings* m = &md->screw;
        static const char* const axes[3] = { "X", "Y", "Z" };
        float deg = m->angle * 180.0f / TL_PI;
        if (p_float(app, TR("Ângulo##screwang"), &deg, 1.0f, -1e5f, 1e5f, "%.1f°")) m->angle = deg * TL_PI / 180.0f;
        p_float(app, TR("Deslocamento do parafuso"), &m->screw_offset, 0.01f, -1e5f, 1e5f, "%.3f m");
        p_int(app, TR("Iterações"), &m->iterations, 0.1f, 1, 10000);
        p_combo(app, TR("Eixo##screwaxis"), &m->axis, axes, 3);
        p_object(app, TR("Objeto do eixo"), &m->object, self, false);
        p_int(app, TR("Passos na viewport"), &m->steps, 0.1f, 1, 10000);
        p_int(app, TR("Passos no render"), &m->render_steps, 0.1f, 1, 10000);
        p_check(app, TR("Juntar"), &m->merge);
        if (m->merge) p_float(app, TR("Distância##screwmerge"), &m->merge_dist, 0.001f, 0.0f, 10.0f, "%.4f m");
        p_check(app, TR("Suave"), &m->smooth);
        p_check(app, TR("Inverter normais"), &m->flip);
        break;
    }
    case MOD_DISPLACE: {
        DisplaceSettings* d = &md->displace;
        static const char* const dirs[4] = { "X", "Y", "Z", N_("Normal") };
        p_combo(app, TR("Direção"), &d->direction, dirs, 4);
        if (d->direction != DISP_NORMAL) p_check(app, TR("Espaço global"), &d->global);
        p_float(app, TR("Força"), &d->strength, 0.01f, -1e5f, 1e5f, "%.3f");
        p_float(app, TR("Nível do meio"), &d->mid_level, 0.01f, -1e5f, 1e5f, "%.3f");
        ui_prop_label(TR("Grupo de vértices"));
        igSetNextItemWidth(-1);
        if (igInputText("##dispgroup", d->vgroup, sizeof d->vgroup, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL))
            changed(app, true);
        igTextDisabled("%s", TR("Sem textura: cada vértice anda (1 - nível do meio) x força."));
        break;
    }
    case MOD_ARMATURE: {
        Object* o = &s->objects[self];
        int cur = o->deform_armature;
        ui_prop_label(TR("Objeto"));
        const char* name = cur >= 0 && cur < s->object_count ? s->objects[cur].name : TR("(nenhum)");
        igSetNextItemWidth(-1);
        if (igBeginCombo("##modarm", name, 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), cur < 0, 0, V2(0, 0)) && cur >= 0) {
                o->deform_armature = -1;
                changed(app, true);
            }
            for (int i = 0; i < s->object_count; i++) {
                if (s->objects[i].type != OBJ_ARMATURE) continue;
                igPushID_Int(i);
                if (igSelectable_Bool(s->objects[i].name, cur == i, 0, V2(0, 0)) && cur != i) {
                    o->deform_armature = i;
                    changed(app, true);
                }
                igPopID();
            }
            igEndCombo();
        }
        if (igCheckbox(TR("Preservar volume"), &o->deform_preserve_volume)) changed(app, true);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Dual quaternions (o Preserve Volume do Blender): as juntas não afinam ao girar."));
        if (o->deform_preserve_volume && o->mesh >= 0) { // the mix per vertex with the plain matrices (I20)
            const Mesh* dm = &s->meshes[o->mesh];
            if (igBeginCombo(TR("Mistura por grupo"), o->deform_dq_blend[0] ? o->deform_dq_blend : TR("(nenhum)"), 0)) {
                if (igSelectable_Bool(TR("(nenhum)"), !o->deform_dq_blend[0], 0, V2(0, 0)) && o->deform_dq_blend[0]) {
                    o->deform_dq_blend[0] = '\0';
                    changed(app, true);
                }
                for (int g = 0; g < dm->vgroup_count; g++) {
                    igPushID_Int(g);
                    bool is = strcmp(o->deform_dq_blend, dm->vgroups[g].name) == 0;
                    if (igSelectable_Bool(dm->vgroups[g].name, is, 0, V2(0, 0)) && !is) {
                        snprintf(o->deform_dq_blend, sizeof o->deform_dq_blend, "%s", dm->vgroups[g].name);
                        changed(app, true);
                    }
                    igPopID();
                }
                igEndCombo();
            }
            if (igIsItemHovered(0))
                igSetTooltip("%s", TR("Um grupo de vértices diz, vértice a vértice, quanto vale o Preservar volume: peso 1 usa dual "
                                      "quaternions, peso 0 as matrizes comuns, e o meio mistura os dois. Sem grupo, tudo é dual quaternion."));
        }
        igTextDisabled("%s", TR("Deforma pelos grupos de vértices com o nome dos ossos."));
        break;
    }
    case MOD_PARTICLE_SYSTEM: {
        int ps = particles_find_uid(s, md->psys.uid);
        if (ps >= 0) igText("%s: %s", TR("Ajustes"), s->particles.settings[s->particles.systems[ps].settings].name);
        igTextDisabled("%s", TR("Os ajustes do sistema ficam na aba Partículas."));
        break;
    }
    case MOD_TENSION: { // I44
        TensionSettings* t = &md->tension;
        p_float(app, TR("Força##tension"), &t->strength, 0.01f, 0.0f, 100.0f, "%.3f");
        p_int(app, TR("Suavizar##tension"), &t->smooth, 0.1f, 0, 100);
        p_vgroup(app, TR("Grupo de vértices"), t->vgroup, self, &t->invert_vgroup);
        igTextDisabled("%s", TR("Atributos: tension, tension_squash, tension_stretch (node Atributo)"));
        break;
    }
    case MOD_GRANULAR_TERRAIN: ui_granular_settings(app, md->object, &md->granular); break;
    case MOD_GRASS: ui_grass_settings(app, md->object, &md->grass); break;
    case MOD_TISSUE: ui_tissue_settings(app, md->object, &md->tissue); break;
    case MOD_BURN: ui_burn_settings(app, md->object, &md->burn); break;
    case MOD_WET_LAYER: ui_wetlayer_settings(app, md->object, &md->wet); break;
    case MOD_COLLISION:
        igTextDisabled("%s", TR("Os ajustes da colisão ficam na aba Física."));
        break;
    case MOD_VOXEL_FLUID:
        igTextDisabled("%s", TR("Os ajustes do fluido em voxels ficam na aba Física."));
        break;
    default: break;
    }
}

static IconId type_icon(int type) {
    const ModifierTypeInfo* ti = modifier_type_info(type);
    return ti ? ti->icon : ICON_MODIFIER;
}

// The panel's menu (Blender's dropdown in the header): the chosen operation, run after the stack is drawn
static void panel_menu(const Modifier* md, int index, int* op, int* op_index) {
    bool one = modifier_type_info(md->type)->only_one;
    int pick = -1;
    if (ui_menu_item(ICON_CHECK, TR("Aplicar"), KM_MOD_APPLY, false, true)) pick = MODOP_APPLY;
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_PROPS_CON_DUPLICATE, false, !one)) pick = MODOP_DUPLICATE;
    if (ui_menu_item(ICON_DUPLICATE, TR("Copiar"), KM_MOD_COPY, false, !one)) pick = MODOP_COPY;
    if (ui_menu_item(ICON_DUPLICATE, TR("Copiar para os selecionados"), -1, false, !one)) pick = MODOP_COPY_TO_SELECTED;
    if (ui_menu_item(ICON_DUPLICATE, TR("Copiar como instância para os selecionados"), -1, false, modifier_type_instanceable(md->type)))
        pick = MODOP_INSTANCE_TO_SELECTED; // I26
    if (md->instance && ui_menu_item(ICON_NONE, TR("Tornar único"), -1, false, true)) pick = MODOP_MAKE_UNIQUE;
    igSeparator();
    if (ui_menu_item(ICON_TRIA_UP, TR("Mover para o primeiro"), -1, false, true)) pick = MODOP_MOVE_FIRST;
    if (ui_menu_item(ICON_TRIA_DOWN, TR("Mover para o último"), -1, false, true)) pick = MODOP_MOVE_LAST;
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Remover"), KM_MOD_DELETE, false, true)) pick = MODOP_DELETE;
    if (pick >= 0) {
        *op = pick;
        *op_index = index;
    }
}

// I26: under the settings, the selection the stage acts on (3ds Max's sub-object selection up the stack) and the
// instance it shares its settings with.
static void stack_extras(App* app, int index, int* op, int* op_index) {
    Scene* s = &app->scene;
    Modifier* md = &s->mods.items[index];
    bool selectable = modifier_type_selectable(md->type);
    if (!selectable && !md->instance) return;
    igSeparator();
    if (selectable) {
        p_vgroup(app, TR("Só na seleção"), md->sel_group, md->object, &md->sel_invert);
        if (igIsItemHovered(0) || igIsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup))
            igSetTooltip("%s", TR("O modificador age só nos vértices deste grupo, pelo peso (o Bevel: nas arestas com as duas pontas nele)"));
        if (igButton(TR("Usar a seleção do Modo Edição"), V2(-1, 0))) {
            *op = MODOP_SEL_FROM_EDIT;
            *op_index = index;
        }
    }
    if (md->instance) {
        igTextDisabled(TR("Instância: %d objetos compartilham estes ajustes"), mods_instance_users(s, index));
        if (igButton(TR("Tornar único"), V2(-1, 0))) {
            *op = MODOP_MAKE_UNIQUE;
            *op_index = index;
        }
    }
}

// One modifier: the shared stack panel (ui_stack.c) with the Edit Mode / Viewport / Render toggles and, when open, its
// settings. The operations that change the stack come back in *op (run after the loop).
static void modifier_panel(App* app, int index, int pos, int* op, int* op_index, int* move_from, int* move_to) {
    Scene* s = &app->scene;
    Modifier* md = &s->mods.items[index];
    uint32_t bits[4];
    UiStackPanel p = { 0 };
    p.dnd_type = "mods";
    p.index = pos;
    p.icon = type_icon(md->type);
    p.active = (md->flags & MODF_ACTIVE) != 0;
    p.icon_active_color = g_theme.icon_modifier;
    p.name = md->name;
    p.expanded = (md->flags & MODF_EXPANDED) != 0;
    // Blender's header: On Cage (the modifiers that keep their input's vertices), Edit Mode, Viewport, Render
    int nt = 0;
    if (modifier_type_cage(md->type)) {
        bits[nt] = MODF_CAGE;
        p.toggles[nt++] = (UiStackToggle){ ICON_MESH, 0, (md->flags & MODF_CAGE) != 0,
                                           TR("Na jaula: o Modo Edição mostra e seleciona os vértices sobre o resultado") };
    }
    bits[nt] = MODF_EDITMODE;
    p.toggles[nt++] = (UiStackToggle){ ICON_EDIT_MODE, 0, (md->flags & MODF_EDITMODE) != 0, TR("Mostrar no Modo Edição"), &md->flags, MODF_EDITMODE };
    bits[nt] = MODF_VIEWPORT;
    p.toggles[nt++] = (UiStackToggle){ ICON_MONITOR, 0, (md->flags & MODF_VIEWPORT) != 0, TR("Mostrar na viewport"), &md->flags, MODF_VIEWPORT };
    bits[nt] = MODF_RENDER;
    p.toggles[nt++] = (UiStackToggle){ ICON_CAMERA, 0, (md->flags & MODF_RENDER) != 0, TR("Usar no render"), &md->flags, MODF_RENDER };
    p.toggle_count = nt;
    p.remove_action = KM_MOD_DELETE;
    UiStackEvent e;
    ui_stack_panel_begin(&p, &e);
    if (igBeginPopup(UI_STACK_MENU, 0)) {
        panel_menu(md, index, op, op_index);
        igEndPopup();
    }
    if (p.expanded) {
        settings(app, md);
        stack_extras(app, index, op, op_index);
    }
    ui_stack_panel_end(&p, &e);
    md = &s->mods.items[index];
    if (e.expand) md->flags ^= MODF_EXPANDED;
    if (e.renamed) {
        mods_rename(s, index, e.name);
        undo_push(app, N_("Renomear modificador"));
        md = &s->mods.items[index];
    }
    if (e.toggled >= 0) {
        bool on = (md->flags & bits[e.toggled]) != 0;
        md->flags ^= bits[e.toggled];
        // On Cage needs Edit Mode (Blender turns it on with the cage); Edit Mode off takes the cage off
        if (bits[e.toggled] == MODF_CAGE && (md->flags & MODF_CAGE)) md->flags |= MODF_EDITMODE;
        if (bits[e.toggled] == MODF_EDITMODE && !(md->flags & MODF_EDITMODE)) md->flags &= ~(uint32_t)MODF_CAGE;
        if (md->type == MOD_MESH_SEQUENCE_CACHE && bits[e.toggled] == MODF_VIEWPORT) s->objects[md->object].cache_on = !on;
        changed(app, true);
    }
    if (e.remove) {
        *op = MODOP_DELETE;
        *op_index = index;
    }
    if (e.hovered) app->mod_hover = index;
    if (e.clicked) mods_set_active(s, index);
    if (e.move_to >= 0) {
        *move_from = e.move_from;
        *move_to = e.move_to;
    }
}

void ui_modifier_add(App* app, int type) {
    Scene* s = &app->scene;
    Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    if (!o) return;
    if (type == MOD_PARTICLE_SYSTEM) { // a new system with new settings (Blender's Add Modifier > Particle System)
        if (particles_add_system(s, s->active) >= 0) undo_push(app, N_("Adicionar sistema de partículas"));
        return;
    }
    if (type == MOD_WEIGHTED_NORMAL) {
        Mesh* m = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
        if (!m) return;
        MeshWeightedNormal wn;
        mesh_wnormal_defaults(&wn);
        wn.on = true;
        mesh_set_wnormal(m, &wn);
        undo_push(app, N_("Adicionar modificador"));
        return;
    }
    app_mod_add(app, type);
}

void ui_modifiers_stack(App* app, Object* o) {
    Scene* s = &app->scene;
    int oi = (int)(o - s->objects);
    mods_sync(s);
    app->mod_hover = -1;
    int idx[TL_MOD_MAX_PER_OBJECT];
    int n = mods_of_object(s, oi, idx, TL_MOD_MAX_PER_OBJECT);
    if (!n && !(o->mesh >= 0 && s->meshes[o->mesh].wn.on))
        igTextDisabled("%s", TR("Sem modificadores. Ctrl+P > Deformar com armature também adiciona o Armature."));
    int op = -1, op_index = -1, move_from = -1, move_to = -1;
    for (int k = 0; k < n; k++) {
        if (s->mods.items[idx[k]].type == MOD_MESH_SEQUENCE_CACHE) {
            ui_mesh_cache_panel(app, o); // its own panel (file, object, samples)
            continue;
        }
        modifier_panel(app, idx[k], k, &op, &op_index, &move_from, &move_to);
        igDummy(V2(0, 2 * ui_s()));
    }
    if (op >= 0) app_mod_op(app, op_index, op);
    else if (move_from >= 0 && move_from < n && move_to >= 0 && move_to < n) { // a panel dragged by its grip
        int at = idx[move_from], dir = move_to > move_from ? 1 : -1;
        for (int step = 0; step < (move_to - move_from) * dir && mods_move(s, at, dir); step++) {
            int ob = s->mods.items[at].object; // follow it: it went to the previous / next one of the object
            do at += dir;
            while (s->mods.items[at].object != ob);
        }
        app_evaluate(app);
        undo_push(app, N_("Mover modificador"));
    }
    ui_wnormal_panel(app, o); // kept on the mesh: always the last of the stack
    double ms = mods_last_ms(s, oi);
    if (n && ms > 0.0) igTextDisabled(TR("Última avaliação: %.1f ms (%d etapas)"), ms, mods_last_ran(s, oi));
    // Shortcuts over a panel (Blender's): Ctrl+A apply, Shift+D duplicate, Ctrl+X / Delete remove, Ctrl+C / Ctrl+V
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !igGetIO_Nil()->WantTextInput;
    if (hovered) {
        int h = app->mod_hover;
        if (h >= 0 && h < s->mods.count) {
            if (input_action(app, KM_MOD_APPLY)) app_mod_op(app, h, MODOP_APPLY);
            else if (input_action(app, KM_PROPS_CON_DUPLICATE)) app_mod_op(app, h, MODOP_DUPLICATE);
            else if (input_action(app, KM_MOD_DELETE)) app_mod_op(app, h, MODOP_DELETE);
            else if (input_action(app, KM_MOD_COPY)) app_mod_op(app, h, MODOP_COPY);
        }
        if (input_action(app, KM_MOD_PASTE)) app_mod_op(app, -1, MODOP_PASTE);
    }
}

// Object > Boolean: Bool Tool (the selected objects cut the active one) and the drawn cut
void ui_boolean_menu(App* app) {
    Scene* s = &app->scene;
    bool two = scene_selected_count(s) >= 2 && s->active >= 0 && s->objects[s->active].type == OBJ_MESH;
    if (!ui_begin_menu(ICON_MODIFIER, TR("Booleano"), true)) return;
    igSeparatorText(TR("Pincel (não destrutivo)"));
    if (ui_menu_item(ICON_MT_BOOL_DIFF, TR("Diferença"), KM_BOOL_DIFFERENCE, false, two)) app_bool_tool(app, BOOLTOOL_DIFFERENCE, true);
    if (ui_menu_item(ICON_MT_BOOL_UNION, TR("União"), KM_BOOL_UNION, false, two)) app_bool_tool(app, BOOLTOOL_UNION, true);
    if (ui_menu_item(ICON_MT_BOOL_INTERSECT, TR("Interseção"), KM_BOOL_INTERSECT, false, two)) app_bool_tool(app, BOOLTOOL_INTERSECT, true);
    if (ui_menu_item(ICON_MT_BOOL_SLICE, TR("Fatiar"), KM_BOOL_SLICE, false, two)) app_bool_tool(app, BOOLTOOL_SLICE, true);
    igSeparatorText(TR("Automático (aplica)"));
    if (ui_menu_item(ICON_MT_BOOL_DIFF, TR("Diferença##auto"), KM_BOOL_AUTO_DIFFERENCE, false, two))
        app_bool_tool(app, BOOLTOOL_DIFFERENCE, false);
    if (ui_menu_item(ICON_MT_BOOL_UNION, TR("União##auto"), KM_BOOL_AUTO_UNION, false, two)) app_bool_tool(app, BOOLTOOL_UNION, false);
    if (ui_menu_item(ICON_MT_BOOL_INTERSECT, TR("Interseção##auto"), KM_BOOL_AUTO_INTERSECT, false, two))
        app_bool_tool(app, BOOLTOOL_INTERSECT, false);
    if (ui_menu_item(ICON_NONE, TR("Fatiar##auto"), KM_BOOL_AUTO_SLICE, false, two)) app_bool_tool(app, BOOLTOOL_SLICE, false);
    igSeparator();
    if (ui_menu_item(ICON_TOOL_SELECT, TR("Corte desenhado..."), KM_BOXCUT, false, true)) app_boxcut_begin(app);
    if (ui_menu_item(ICON_CHECK, TR("Aplicar booleanos do ativo"), -1, false, s->active >= 0)) app_mods_apply_all(app, true);
    ui_end_menu();
}

// The drawn cut: its outline over the viewport and what the keys do
void ui_boxcut_overlay(App* app, ImDrawList* dl) {
    if (!app_boxcut_active(app)) return;
    float xy[160][2];
    int n = app_boxcut_outline(app, xy, 160);
    ImU32 col = COL32(255, 160, 60, 255), fill = COL32(255, 160, 60, 50);
    for (int i = 0; i + 1 < n; i++) ImDrawList_AddLine(dl, V2(xy[i][0], xy[i][1]), V2(xy[i + 1][0], xy[i + 1][1]), col, 2 * ui_s());
    if (n >= 3) {
        ImDrawList_AddLine(dl, V2(xy[n - 1][0], xy[n - 1][1]), V2(xy[0][0], xy[0][1]), col, 2 * ui_s());
        for (int i = 1; i + 1 < n; i++)
            ImDrawList_AddTriangleFilled(dl, V2(xy[0][0], xy[0][1]), V2(xy[i][0], xy[i][1]), V2(xy[i + 1][0], xy[i + 1][1]), fill);
    }
    static const char* const shapes[3] = { N_("Retângulo"), N_("Círculo"), N_("Polígono") };
    static const char* const modes[BOXCUT_MODE_COUNT] = { N_("Diferença"), N_("União"), N_("Fatiar"), N_("Embutir") };
    char line[256];
    snprintf(line, sizeof line, TR("Corte desenhado: %s, %s  |  Tab: modo  1/2/3: forma  Ctrl: encaixe  Clique direito: cancelar"),
             TR(shapes[app_boxcut_shape(app) % 3]), TR(modes[app_boxcut_mode(app) % BOXCUT_MODE_COUNT]));
    View3D* v = &app->view;
    ImDrawList_AddText_Vec2(dl, V2(v->x + 60 * ui_s(), v->y + v->h - 40 * ui_s()), COL32(255, 220, 180, 255), line, NULL);
}

// One modifier's panel, alone (plan item MI13: an "input" tab of the Maya profile's Attribute Editor, ui_attr_editor.c):
// the same panel the stack draws, with its menu, toggles and remove button.
void ui_modifier_one(App* app, int index) {
    Scene* s = &app->scene;
    if (index < 0 || index >= s->mods.count) return;
    mods_sync(s);
    int op = -1, op_index = -1, move_from = -1, move_to = -1;
    if (s->mods.items[index].type == MOD_MESH_SEQUENCE_CACHE) ui_mesh_cache_panel(app, &s->objects[s->mods.items[index].object]);
    else modifier_panel(app, index, 0, &op, &op_index, &move_from, &move_to);
    if (op >= 0) app_mod_op(app, op_index, op);
}
