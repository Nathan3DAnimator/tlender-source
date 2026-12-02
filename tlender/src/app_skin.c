// The skin layers in the app (app_skin.h; plan item I19).
#include "app_skin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "skin_layers.h"

// The mesh the panel works on: the active object's
static Mesh* skin_mesh(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return NULL;
    Object* o = &s->objects[s->active];
    return o->type == OBJ_MESH && o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
}

static void skin_done(App* app, const char* label) {
    app_evaluate(app);
    undo_push(app, label);
}

void app_skin_layers_enable(App* app, bool on) {
    Mesh* m = skin_mesh(app);
    if (!m || on == skin_layers_on(m)) return;
    if (on) {
        if (!skin_layers_enable(m)) {
            app_set_status(app, TR("Memória insuficiente para as camadas de pesos"));
            return;
        }
        app_set_status(app, TR("Camadas de pesos ligadas: os pesos atuais viraram a camada Base"));
        skin_done(app, N_("Ligar camadas de pesos"));
    } else {
        skin_layers_flatten(m);
        app_set_status(app, TR("Camadas de pesos achatadas: os grupos ficaram com o resultado"));
        skin_done(app, N_("Achatar camadas de pesos"));
    }
}

void app_skin_layer_add(App* app) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m)) return;
    if (skin_layer_add(m, TR("Camada")) < 0) return;
    skin_done(app, N_("Nova camada de pesos"));
}

void app_skin_layer_remove(App* app) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m)) return;
    if (!skin_layer_remove(m, m->skl->active)) {
        app_set_status(app, TR("A última camada não pode ser removida: desligue Usar camadas para achatar"));
        return;
    }
    skin_done(app, N_("Remover camada de pesos"));
}

void app_skin_layer_duplicate(App* app) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m) || skin_layer_duplicate(m, m->skl->active) < 0) return;
    skin_done(app, N_("Duplicar camada de pesos"));
}

void app_skin_layer_move(App* app, int dir) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m) || !skin_layer_move(m, m->skl->active, dir)) return;
    skin_done(app, N_("Mover camada de pesos"));
}

void app_skin_layer_set_active(App* app, int layer) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m) || layer == m->skl->active) return;
    if (app->stroke.active) return; // a stroke is writing into the active layer
    skin_layer_set_active(m, layer);
}

void app_skin_layer_opacity(App* app, int layer, float opacity, bool done) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m)) return;
    if (layer >= 0 && layer < m->skl->count && m->skl->layers[layer].opacity != opacity) {
        skin_layer_set_opacity(m, layer, opacity);
        app_evaluate(app);
    }
    if (done) undo_push(app, N_("Opacidade da camada de pesos"));
}

void app_skin_layer_enabled(App* app, int layer, bool enabled) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m)) return;
    skin_layer_set_enabled(m, layer, enabled);
    skin_done(app, enabled ? N_("Ligar camada de pesos") : N_("Desligar camada de pesos"));
}

void app_skin_layer_rename(App* app, int layer, const char* name) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m) || !name || !name[0]) return;
    skin_layer_rename(m, layer, name);
    undo_push(app, N_("Renomear camada de pesos"));
}

void app_skin_layer_mask(App* app, int layer, int how) {
    Mesh* m = skin_mesh(app);
    if (!m || !skin_layers_on(m)) return;
    if (how == 1) {
        if (m->vgroup_active < 0 || m->vgroup_active >= m->vgroup_count) return;
        skin_layer_mask_from_group(m, layer, m->vgroup_active);
    } else if (how == 2) {
        skin_layer_mask_from_selection(m, layer);
    } else {
        skin_layer_mask_clear(m, layer);
    }
    skin_done(app, N_("Máscara da camada de pesos"));
}

void app_skin_group_lock(App* app, int group, bool locked) {
    Mesh* m = skin_mesh(app);
    if (!m || group < 0 || group >= m->vgroup_count || skin_group_locked(m, group) == locked) return;
    skin_group_set_locked(m, group, locked);
    undo_push(app, locked ? N_("Travar grupo de vértices") : N_("Destravar grupo de vértices"));
}

// --- Copy and paste of a vertex's weights ------------------------------------------------------------------------

static struct {
    int count;
    char (*names)[TL_VGROUP_NAME_LEN];
    float* w;
} g_clip;

void app_skin_free(void) {
    free(g_clip.names);
    free(g_clip.w);
    memset(&g_clip, 0, sizeof g_clip);
}

bool app_skin_has_copy(void) { return g_clip.count > 0; }

void app_skin_copy_vertex(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    uint32_t n = 0, from = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) from = v, n++;
    if (n != 1) {
        app_set_status(app, TR("Copiar pesos: selecione um só vértice (%u selecionados)"), n);
        return;
    }
    app_skin_free();
    int cnt = 0;
    for (int g = 0; g < m->vgroup_count; g++) cnt += m->vgroups[g].w[from] > 0.0f ? 1 : 0;
    g_clip.names = calloc(cnt ? (size_t)cnt : 1, sizeof *g_clip.names);
    g_clip.w = calloc(cnt ? (size_t)cnt : 1, sizeof *g_clip.w);
    if (!g_clip.names || !g_clip.w) {
        app_skin_free();
        return;
    }
    for (int g = 0; g < m->vgroup_count; g++) {
        if (m->vgroups[g].w[from] <= 0.0f) continue;
        memcpy(g_clip.names[g_clip.count], m->vgroups[g].name, sizeof g_clip.names[0]);
        g_clip.w[g_clip.count++] = m->vgroups[g].w[from];
    }
    app_set_status(app, TR("Pesos do vértice copiados (%d grupo(s))"), g_clip.count);
}

void app_skin_paste_vertex(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m || !g_clip.count) return;
    int keep = m->vgroup_active;
    bool had = m->vgroup_count > 0;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    int* dst = malloc(sizeof *dst * (size_t)g_clip.count);
    uint32_t n = 0;
    if (dst) {
        for (int k = 0; k < g_clip.count; k++) {
            dst[k] = mesh_vgroup_find(m, g_clip.names[k]);
            if (dst[k] < 0) dst[k] = mesh_vgroup_add(m, g_clip.names[k]);
        }
        if (had) m->vgroup_active = keep;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            if (!m->vsel[v]) continue;
            for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[v] = 0.0f;
            for (int k = 0; k < g_clip.count; k++)
                if (dst[k] >= 0) m->vgroups[dst[k]].w[v] = g_clip.w[k];
            n++;
        }
        mesh_weights_changed(m);
    }
    free(dst);
    skin_tool_end(m, &guard, false);
    app_set_status(app, TR("Pesos colados em %u vértice(s)"), n);
    if (n) skin_done(app, N_("Colar pesos do vértice"));
}

// --- Transfer and voxel bind -----------------------------------------------------------------------------------

void app_skin_transfer(App* app) {
    Scene* s = &app->scene;
    Mesh* dst = skin_mesh(app);
    if (!dst) return;
    Object* od = &s->objects[s->active];
    int from = -1, others = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (i == s->active || !o->selected || o->type != OBJ_MESH || o->mesh < 0) continue;
        from = i, others++;
    }
    if (others != 1) {
        app_set_status(app, TR("Transferir pesos: selecione a malha de origem e, por último, a de destino (ativa)"));
        return;
    }
    const Object* os = &s->objects[from];
    const Mesh* src = &s->meshes[os->mesh];
    if (src == dst || !src->vgroup_count) {
        app_set_status(app, TR("Transferir pesos: a malha de origem não tem grupos de vértices"));
        return;
    }
    mat4 inv;
    if (!mat4_inverse(object_matrix(od), &inv)) return;
    mat4 rel = mat4_mul(inv, object_matrix(os));
    double t0 = tl_time_seconds();
    SkinLockGuard guard;
    skin_tool_begin(dst, &guard);
    uint32_t n = skin_transfer_weights(src, rel, dst, false, 0.0f);
    skin_tool_end(dst, &guard, false);
    app_set_status(app, TR("Pesos de %s transferidos para %u vértice(s) de %s em %.2f s"), os->name, n, od->name, tl_time_seconds() - t0);
    if (n) skin_done(app, N_("Transferir pesos"));
}

SkinVoxelSettings* app_skin_voxel_settings(void) {
    static SkinVoxelSettings st = { 64, 0.2f, 4 };
    return &st;
}

bool app_skin_voxel_bind(App* app, int object, const Armature* a, mat4 rel) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count || !a) return false;
    Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    Mesh* m = &s->meshes[o->mesh];
    const SkinVoxelSettings* vs = app_skin_voxel_settings();
    SkinVoxelStats st;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    int groups = skin_voxel_bind(a, rel, m, vs->resolution, vs->falloff, vs->max_influences, &st);
    skin_tool_end(m, &guard, false);
    if (!groups) {
        app_set_status(app, TR("Voxel bind: nada a fazer (a armature não tem ossos de deformação ou a malha não tem faces)"));
        return false;
    }
    if (st.unreached)
        app_set_status(app, TR("Voxel bind de %s: %d ossos, grade %d x %d x %d em %.2f s; %u vértice(s) sem caminho até um osso ficaram com o osso mais próximo"), o->name,
                       st.bones, st.res[0], st.res[1], st.res[2], st.seconds, st.unreached);
    else
        app_set_status(app, TR("Voxel bind de %s: %d ossos, grade %d x %d x %d em %.2f s"), o->name, st.bones, st.res[0], st.res[1], st.res[2], st.seconds);
    return true;
}

void app_skin_voxel_bind_active(App* app) {
    Scene* s = &app->scene;
    Object* o = app_mode_object(app);
    if (!o && s->active >= 0 && s->active < s->object_count) o = &s->objects[s->active];
    if (!o || o->type != OBJ_MESH) return;
    int ai = object_deform_armature(s, o);
    const Armature* a = ai >= 0 ? object_armature_c(s, &s->objects[ai]) : NULL;
    mat4 inv;
    if (!a || !mat4_inverse(object_matrix(o), &inv)) {
        app_set_status(app, TR("Voxel bind: a malha precisa de um modificador Armature com uma armature"));
        return;
    }
    if (app_skin_voxel_bind(app, (int)(o - s->objects), a, mat4_mul(inv, object_matrix(&s->objects[ai])))) skin_done(app, N_("Voxel bind"));
}
