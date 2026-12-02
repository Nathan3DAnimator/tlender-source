// Correctives by pose in the app (app_poseinterp.h; plan item I22).
#include "app_poseinterp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "modifier.h"
#include "pose_interp.h"
#include "rig.h"
#include "shapekey.h"

static int pin_object(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return -1;
    const Object* o = &s->objects[s->active];
    return o->type == OBJ_MESH && o->mesh >= 0 ? s->active : -1;
}

static const Armature* pin_armature(App* app, int object) {
    Scene* s = &app->scene;
    int ai = object >= 0 ? object_deform_armature(s, &s->objects[object]) : -1;
    return ai >= 0 ? object_armature_c(s, &s->objects[ai]) : NULL;
}

static PoseInterp* pin_at(App* app, int index) {
    Scene* s = &app->scene;
    return index >= 0 && index < s->rig.interp_count ? &s->rig.interps[index] : NULL;
}

static void pin_done(App* app, const char* label) {
    app_evaluate(app);
    undo_push(app, label);
}

void app_pin_add(App* app) {
    Scene* s = &app->scene;
    int obj = pin_object(app);
    const Armature* a = pin_armature(app, obj);
    if (obj < 0 || !a) {
        app_set_status(app, TR("Corretivas por pose: a malha ativa precisa de um modificador Armature"));
        return;
    }
    int idx = pose_interp_add(s, obj, TR("Interpolador de pose"));
    if (idx < 0) return;
    if (a->active >= 0 && a->active < a->bone_count) pose_interp_add_bone(s, idx, a->bones[a->active].name);
    pin_done(app, N_("Novo interpolador de pose"));
}

void app_pin_remove(App* app, int index) {
    if (!pin_at(app, index)) return;
    pose_interp_remove(&app->scene, index);
    pin_done(app, N_("Remover interpolador de pose"));
}

void app_pin_add_bone(App* app, int index) {
    PoseInterp* pi = pin_at(app, index);
    const Armature* a = pi ? pin_armature(app, pi->object) : NULL;
    if (!a || a->active < 0 || a->active >= a->bone_count) {
        app_set_status(app, TR("Corretivas por pose: escolha o osso ativo na armature que deforma a malha"));
        return;
    }
    if (!pose_interp_add_bone(&app->scene, index, a->bones[a->active].name)) {
        app_set_status(app, TR("Corretivas por pose: o osso já está na lista ou a lista está cheia (%d)"), TL_POSE_INTERP_DRIVERS);
        return;
    }
    pin_done(app, N_("Osso do interpolador de pose"));
}

void app_pin_remove_bone(App* app, int index, int bone) {
    if (!pin_at(app, index)) return;
    pose_interp_remove_bone(&app->scene, index, bone);
    pin_done(app, N_("Osso do interpolador de pose"));
}

void app_pin_add_pose(App* app, int index, bool neutral) {
    Scene* s = &app->scene;
    PoseInterp* pi = pin_at(app, index);
    if (!pi) return;
    if (!pi->bone_count) {
        app_set_status(app, TR("Corretivas por pose: adicione antes um osso ao interpolador"));
        return;
    }
    const char* key = "";
    if (!neutral) {
        const Mesh* m = &s->meshes[s->objects[pi->object].mesh];
        if (!m->sk || m->sk->active <= 0 || m->sk->active >= m->sk->count) {
            app_set_status(app, TR("Corretivas por pose: escolha a shape key (que não seja a Basis) que esta pose vai ligar"));
            return;
        }
        key = m->sk->keys[m->sk->active].name;
    }
    if (pose_interp_add_pose(s, index, "", key) < 0) {
        app_set_status(app, TR("Corretivas por pose: não foi possível ler os ossos (confira os nomes) ou a lista de poses está cheia"));
        return;
    }
    pin_done(app, N_("Nova pose do interpolador"));
}

void app_pin_update_pose(App* app, int index, int pose) {
    if (!pose_interp_update_pose(&app->scene, index, pose)) return;
    pin_done(app, N_("Atualizar pose do interpolador"));
}

void app_pin_remove_pose(App* app, int index, int pose) {
    if (!pin_at(app, index)) return;
    pose_interp_remove_pose(&app->scene, index, pose);
    pin_done(app, N_("Remover pose do interpolador"));
}

void app_pin_set_radius(App* app, int index, float radius, bool done) {
    PoseInterp* pi = pin_at(app, index);
    if (!pi) return;
    if (pi->radius != radius) {
        pi->radius = radius < 0.05f ? 0.05f : radius;
        rig_touch(&app->scene);
        app_evaluate(app);
    }
    if (done) undo_push(app, N_("Raio do interpolador de pose"));
}

void app_pin_set_enabled(App* app, int index, bool enabled) {
    PoseInterp* pi = pin_at(app, index);
    if (!pi || pi->enabled == enabled) return;
    pi->enabled = enabled;
    rig_touch(&app->scene);
    pin_done(app, enabled ? N_("Ligar interpolador de pose") : N_("Desligar interpolador de pose"));
}

void app_corrective_sculpt_copy(App* app) {
    Scene* s = &app->scene;
    int obj = pin_object(app);
    if (obj < 0 || app->mode != MODE_OBJECT) {
        app_set_status(app, TR("Corretiva na pose: no Modo Objeto, com a malha do personagem ativa"));
        return;
    }
    char base[sizeof s->objects[obj].name];
    snprintf(base, sizeof base, "%s", s->objects[obj].name);
    scene_select_only(s, obj);
    int before = s->object_count;
    scene_duplicate_selected(s);
    if (s->object_count != before + 1) return;
    int copy = s->object_count - 1;
    Object* c = &s->objects[copy];
    Mesh* cm = &s->meshes[c->mesh];
    // the copy is what the character looks like now: the keys' mix, then the modifiers (the Armature included)
    if (cm->sk) shapekeys_clear_all(cm, true);
    char err[160] = "";
    if (mods_count_of(s, copy) > 0 && !mods_apply_all(s, copy, false, err, sizeof err)) {
        app_set_status(app, TR("Corretiva na pose: não foi possível aplicar os modificadores na cópia (%s)"), err);
    }
    c = &s->objects[copy];
    c->deform_modifier = false;
    c->deform_armature = -1;
    int own[64];
    int n = pose_interps_of(s, copy, own, 64);
    for (int k = (n > 64 ? 64 : n) - 1; k >= 0; k--) pose_interp_remove(s, own[k]);
    snprintf(c->name, sizeof c->name, "%.*s.pose", (int)sizeof c->name - 6, base);
    scene_select_only(s, copy);
    s->active = copy;
    app_set_status(app, TR("Cópia %s criada: esculpa nela como a pose deve ficar; depois selecione-a, por último o personagem, e use Aplicar como corretiva"), c->name);
    pin_done(app, N_("Cópia para esculpir na pose"));
}

void app_corrective_apply(App* app) {
    Scene* s = &app->scene;
    int obj = pin_object(app);
    if (obj < 0 || app->mode != MODE_OBJECT) {
        app_set_status(app, TR("Corretiva na pose: no Modo Objeto, com a malha do personagem ativa"));
        return;
    }
    int from = -1, others = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (i == obj || !o->selected || o->type != OBJ_MESH || o->mesh < 0) continue;
        from = i, others++;
    }
    Object* od = &s->objects[obj];
    Mesh* dm = &s->meshes[od->mesh];
    if (others != 1) {
        app_set_status(app, TR("Corretiva na pose: selecione a malha esculpida e, por último, o personagem (ativo)"));
        return;
    }
    const Object* os = &s->objects[from];
    const Mesh* sm = &s->meshes[os->mesh];
    if (sm->vert_count != dm->vert_count) {
        app_set_status(app, TR("Corretiva na pose: a malha esculpida tem %u vértices e o personagem %u (precisam ser os mesmos)"), sm->vert_count, dm->vert_count);
        return;
    }
    mat4 inv;
    if (!mat4_inverse(object_matrix(od), &inv)) return;
    mat4 rel = mat4_mul(inv, object_matrix(os));
    vec3* target = malloc(sizeof *target * (dm->vert_count ? dm->vert_count : 1));
    if (!target) return;
    for (uint32_t v = 0; v < dm->vert_count; v++) target[v] = mat4_mul_point(rel, sm->co[v]);
    char name[TL_SHAPEKEY_NAME_LEN];
    if (dm->sk) shapekey_unique_name(dm->sk, -1, TR("Corretiva"), name);
    else snprintf(name, sizeof name, "%s", TR("Corretiva"));
    float err = 0.0f;
    int k = corrective_from_posed(s, obj, target, name, &err);
    free(target);
    if (k < 0) {
        app_set_status(app, TR("Corretiva na pose: não foi possível criar a shape key"));
        return;
    }
    dm->sk->active = k;
    // the pose goes to the character's interpolator, when it has one with bones
    int own[8];
    int n = pose_interps_of(s, obj, own, 8);
    bool posed = false;
    for (int i = 0; i < n && i < 8 && !posed; i++) {
        PoseInterp* pi = &s->rig.interps[own[i]];
        if (!pi->bone_count) continue;
        bool neutral = false;
        for (int p = 0; p < pi->pose_count; p++) neutral = neutral || !pi->poses[p].key[0];
        if (!neutral) pose_interp_add_neutral(s, own[i]);
        posed = pose_interp_add_pose(s, own[i], "", dm->sk->keys[k].name) >= 0;
    }
    if (posed) app_set_status(app, TR("Corretiva %s criada (maior diferença %.1e m) e ligada a esta pose no interpolador"), dm->sk->keys[k].name, err);
    else app_set_status(app, TR("Corretiva %s criada com valor 1 (maior diferença %.1e m); sem interpolador de pose, o valor fica por sua conta"), dm->sk->keys[k].name, err);
    pin_done(app, N_("Corretiva na pose"));
}
