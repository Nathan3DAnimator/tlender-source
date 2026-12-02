// Shape keys in the app (Blender's Shape Keys panel operators): the active mesh object's keys; each operator is one
// undo step. In Edit Mode the active key is the edited one: choosing another leaves and enters again (the edits go to
// the old key, the new one is loaded), as Blender's edit mesh does.
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "app.h"
#include "i18n.h"
#include "shapekey.h"

Mesh* app_shapekey_mesh(App* app, int* object) {
    Scene* s = &app->scene;
    int i = app->mode == MODE_EDIT && app->edit_object >= 0 ? app->edit_object : s->active;
    if (object) *object = i;
    if (i < 0 || i >= s->object_count) return NULL;
    Object* o = &s->objects[i];
    return o->type == OBJ_MESH && o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
}

bool app_shapekey_editing(App* app) {
    Mesh* m = app_shapekey_mesh(app, NULL);
    return m && app_edit_mesh(app) == m;
}

static void changed(App* app, const char* label) {
    app_evaluate(app);
    undo_push(app, label);
}

void app_shapekey_add(App* app, bool from_mix) {
    Mesh* m = app_shapekey_mesh(app, NULL);
    if (!m) return;
    if (from_mix && app_shapekey_editing(app)) {
        app_set_status(app, TR("Saia do Modo Edição para criar a partir da mistura"));
        return;
    }
    if (shapekey_add(m, NULL, from_mix) < 0) {
        app_set_status(app, TR("Memória insuficiente"));
        return;
    }
    changed(app, from_mix ? N_("Nova shape key da mistura") : N_("Nova shape key"));
}

void app_shapekey_remove(App* app) {
    Mesh* m = app_shapekey_mesh(app, NULL);
    if (!m || !m->sk) return;
    if (app_shapekey_editing(app) && (m->sk->active == m->sk->edit_key || m->sk->active == 0)) {
        app_set_status(app, TR("No Modo Edição não dá para remover a Basis nem a chave editada"));
        return;
    }
    shapekey_remove(m, m->sk->active);
    changed(app, N_("Remover shape key"));
}

void app_shapekey_move(App* app, int dir) {
    Mesh* m = app_shapekey_mesh(app, NULL);
    if (!m || !m->sk || app_shapekey_editing(app)) return;
    int k = m->sk->active;
    if (shapekey_move(m, k, dir) == k) return;
    changed(app, N_("Mover shape key"));
}

void app_shapekey_set_active(App* app, int k) {
    Mesh* m = app_shapekey_mesh(app, NULL);
    if (!m || !m->sk || k < 0 || k >= m->sk->count || k == m->sk->active) return;
    bool editing = app_shapekey_editing(app);
    if (editing) shapekeys_edit_end(m);
    m->sk->active = k; // no touch: only the Shape Key Lock depends on it (the evaluation hashes it)
    if (editing) shapekeys_edit_begin(m);
    changed(app, N_("Shape key ativa"));
}

void app_shapekey_rename(App* app, int k, const char* name) {
    int obj = -1;
    Mesh* m = app_shapekey_mesh(app, &obj);
    if (!m || !m->sk || k < 0 || k >= m->sk->count || !name[0] || strcmp(m->sk->keys[k].name, name) == 0) return;
    char old[TL_SHAPEKEY_NAME_LEN];
    shapekey_rename(m, k, name, old);
    rig_shapekey_renamed(&app->scene, app->scene.objects[obj].mesh, old, m->sk->keys[k].name);
    changed(app, N_("Renomear shape key"));
}

// A value edited in the UI: autokey on the current frame (one key per release).
void app_shapekey_value_edited(App* app, int k, bool released) {
    int obj = -1;
    Mesh* m = app_shapekey_mesh(app, &obj);
    if (!m || !m->sk || k < 0 || k >= m->sk->count) return;
    if (released && app->autokey) app_shapekey_key_value(app, k, false);
    app_evaluate(app);
    if (released) undo_push(app, N_("Valor da shape key"));
}

void app_shapekey_key_value(App* app, int k, bool undo) {
    int obj = -1;
    Mesh* m = app_shapekey_mesh(app, &obj);
    if (!m || !m->sk || k <= 0 || k >= m->sk->count) return;
    Scene* s = &app->scene;
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(m->sk->keys[k].name, path, sizeof path);
    int r = anim_key_prop(s, obj, "", path, m->sk->keys[k].value, (float)s->frame_current, s->layer_active);
    if (r < 0) {
        app_set_status(app, TR("A camada ativa está travada"));
        return;
    }
    if (undo) {
        app_anim_changed(app);
        undo_push(app, N_("Inserir keyframe"));
        app_set_status(app, TR("Keyframe de %s no quadro %d"), m->sk->keys[k].name, s->frame_current);
    }
}

void app_shapekey_op(App* app, ShapeKeyOp op) {
    Scene* s = &app->scene;
    int obj = -1;
    Mesh* m = app_shapekey_mesh(app, &obj);
    if (!m) return;
    bool editing = app_shapekey_editing(app);
    if (editing && op != SKOP_LOCK_ALL && op != SKOP_UNLOCK_ALL && op != SKOP_CLEAR) {
        app_set_status(app, TR("Saia do Modo Edição para usar esta operação"));
        return;
    }
    ShapeKeys* sk = m->sk;
    int k = sk ? sk->active : -1;
    switch (op) {
    case SKOP_DUPLICATE:
        if (shapekey_duplicate(m, k) >= 0) changed(app, N_("Duplicar shape key"));
        break;
    case SKOP_TRANSFER: { // Copy from Objects: the active key of another selected mesh object with the same vertices
        for (int i = 0; i < s->object_count; i++) {
            Object* o = &s->objects[i];
            if (i == obj || !o->selected || o->type != OBJ_MESH || o->mesh < 0) continue;
            const Mesh* src = &s->meshes[o->mesh];
            if (src->vert_count != m->vert_count || !src->sk) continue;
            if (shapekey_transfer(m, src) >= 0) {
                changed(app, N_("Copiar shape key de objetos"));
                return;
            }
        }
        app_set_status(app, TR("Selecione outra malha com shape keys e a mesma contagem de vértices"));
        break;
    }
    case SKOP_FLIP: {
        int failed = 0;
        int n = shapekey_flip(m, k, &failed);
        changed(app, N_("Espelhar shape key"));
        if (failed) app_set_status(app, TR("%d vértices espelhados, %d sem par"), n, failed);
        else app_set_status(app, TR("%d vértices espelhados"), n);
        break;
    }
    case SKOP_LOCK_ALL:
    case SKOP_UNLOCK_ALL:
        shapekeys_lock_all(m, op == SKOP_LOCK_ALL);
        changed(app, op == SKOP_LOCK_ALL ? N_("Travar todas as shape keys") : N_("Destravar todas as shape keys"));
        break;
    case SKOP_MAKE_BASIS:
        if (k > 0) {
            shapekey_make_basis(m, k);
            changed(app, N_("Tornar Basis"));
        }
        break;
    case SKOP_APPLY_BASIS:
        if (k > 0) {
            shapekey_apply_to_basis(m, k);
            changed(app, N_("Aplicar à Basis"));
        }
        break;
    case SKOP_APPLY_ALL:
        shapekeys_clear_all(m, true);
        changed(app, N_("Aplicar todas as shape keys"));
        break;
    case SKOP_DELETE_ALL:
        shapekeys_clear_all(m, false);
        changed(app, N_("Apagar todas as shape keys"));
        break;
    case SKOP_CLEAR:
        shapekeys_clear_values(m);
        if (app->autokey)
            for (int i = 1; sk && i < sk->count; i++) app_shapekey_key_value(app, i, false);
        changed(app, N_("Zerar os pesos das shape keys"));
        break;
    case SKOP_RETIME:
        shapekeys_retime(m);
        shapekeys_touch(m);
        changed(app, N_("Reajustar o tempo das shape keys"));
        break;
    case SKOP_MOVE_TOP:
    case SKOP_MOVE_BOTTOM:
        if (k > 0 && shapekey_move(m, k, op == SKOP_MOVE_TOP ? -2 : 2) != k) changed(app, N_("Mover shape key"));
        break;
    }
}

void app_shapekey_blend(App* app, int k, float blend, bool add) {
    Mesh* m = app_edit_mesh(app);
    if (!m || !m->sk || m->sk->edit_key < 0) return;
    if (shapekeys_edit_locked(m)) {
        app_set_status(app, TR("A shape key ativa está travada"));
        return;
    }
    uint32_t n = shapekeys_blend_from_shape(m, k, blend, add);
    if (!n) {
        app_set_status(app, TR("Selecione vértices"));
        return;
    }
    undo_push(app, N_("Misturar da shape key"));
}

void app_shapekey_propagate(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m || !m->sk || m->sk->edit_key < 0) return;
    uint32_t n = shapekeys_propagate_to_all(m);
    if (!n) {
        app_set_status(app, TR("Selecione vértices"));
        return;
    }
    undo_push(app, N_("Propagar para as shape keys"));
    app_set_status(app, TR("%u vértices propagados para todas as shape keys"), n);
}
