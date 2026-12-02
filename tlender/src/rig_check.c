#include "rig_check.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "rig.h"
#include "scene.h"

const char* rig_check_kind_name(int kind) {
    static const char* const names[RIGCHK_COUNT] = {
        N_("Ciclo de dependência"),
        N_("Restrição sem alvo"),
        N_("Driver com erro"),
        N_("Controle deformando a malha"),
        N_("Osso de deformação sem pesos"),
        N_("Escala não uniforme em osso de deformação"),
        N_("Vértices acima do limite de influências"),
        N_("Pesos que não somam 1"),
        N_("Grupo de vértices sem osso de deformação"),
    };
    return kind >= 0 && kind < RIGCHK_COUNT ? names[kind] : "";
}

bool rig_check_is_error(int kind) { return kind <= RIGCHK_DRIVER_ERROR; }

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// A bone that reads as a control or a mechanism: a custom shape, or Rigify / mGear style names.
static bool looks_like_control(const Bone* b) {
    if (b->shape != BSHAPE_BONE) return true;
    static const char* const prefix[] = { "CTRL", "ctrl", "MCH", "mch", "ik_", "IK_", "fk_", "FK_" };
    static const char* const part[] = { "_ctrl", "_ik", "_pole", "_fk", ".ctrl", "-ctrl" };
    for (size_t i = 0; i < sizeof prefix / sizeof *prefix; i++)
        if (strncmp(b->name, prefix[i], strlen(prefix[i])) == 0) return true;
    for (size_t i = 0; i < sizeof part / sizeof *part; i++)
        if (strstr(b->name, part[i])) return true;
    return false;
}

void rig_deform_group_mask(const Scene* s, int mesh_object, int arm, uint8_t* mask) {
    const Object* o = &s->objects[mesh_object];
    const Mesh* m = &s->meshes[o->mesh];
    const Armature* a = object_armature_c(s, &s->objects[arm]);
    for (int g = 0; g < m->vgroup_count; g++) {
        int b = a ? armature_find_bone(a, m->vgroups[g].name) : -1;
        mask[g] = b >= 0 && a->bones[b].deform;
    }
}

// The mesh objects arm deforms (Armature modifier).
static bool deformed_by(const Scene* s, int object, int arm) {
    const Object* o = &s->objects[object];
    return o->type == OBJ_MESH && o->mesh >= 0 && o->deform_modifier && o->deform_armature == arm;
}

// Vertices over the limit and not normalized, counted over the deform groups (mask). One of them (the first) per
// vertex when `select`: the vertices of `kind` become the selection.
static void weight_counts(Mesh* m, const uint8_t* mask, int limit, uint32_t* over, uint32_t* unnormalized, int select) {
    *over = *unnormalized = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        int n = 0;
        float sum = 0.0f;
        for (int g = 0; g < m->vgroup_count; g++) {
            float w = m->vgroups[g].w[v];
            if (!mask[g] || w <= 0.0f) continue;
            n++;
            sum += w;
        }
        bool o = limit > 0 && n > limit, u = n > 0 && fabsf(sum - 1.0f) > 1e-3f;
        *over += o;
        *unnormalized += u;
        if (select == RIGCHK_OVER_LIMIT) m->vsel[v] = o;
        if (select == RIGCHK_NOT_NORMALIZED) m->vsel[v] = u;
    }
}

static bool add(RigIssue* out, int* n, int cap, RigIssue is) {
    if (*n >= cap) return false;
    out[(*n)++] = is;
    return true;
}

static int cmp_issue(const void* pa, const void* pb) {
    const RigIssue *a = pa, *b = pb;
    return a->kind - b->kind;
}

int rig_check(Scene* s, int arm, int limit, RigIssue* out, int cap) {
    if (arm < 0 || arm >= s->object_count) return 0;
    Armature* a = object_armature(s, &s->objects[arm]);
    if (!a) return 0;
    rig_evaluate(s); // cycles and driver errors of the current graph
    int n = 0;
    RigIssue base = { 0, arm, -1, -1, -1, -1, 0, false };
    // --- the rig ---
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bo = &a->bones[b];
        if (rig_bone_in_cycle(s, a, b)) {
            RigIssue is = base;
            is.kind = RIGCHK_CYCLE;
            is.bone = b;
            add(out, &n, cap, is);
        }
        for (int k = 0; k < bo->con_count; k++) {
            const BoneConstraint* c = &bo->cons[k];
            if (!c->enabled) continue;
            const Armature* ta = a;
            bool ok = true;
            if (c->target_obj[0]) {
                int to = find_object(s, c->target_obj);
                ok = to >= 0;
                ta = ok && s->objects[to].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[to]) : NULL;
                if (ok && ta && c->target[0] && armature_find_bone(ta, c->target) < 0) ok = false;
            } else if (constraint_has_target(c->type) && !constraint_uses_list(c->type)) {
                ok = c->target[0] && armature_find_bone(a, c->target) >= 0;
            }
            if (ok && c->type == CON_IK && c->pole[0] && ta) ok = armature_find_bone(ta, c->pole) >= 0;
            if (ok && constraint_uses_list(c->type)) {
                int count = con_list_count(c);
                ok = count > 0;
                char name[TL_BONE_NAME_LEN];
                for (int i = 0; i < count && ok && ta; i++)
                    ok = con_list_get(c, i, name) && armature_find_bone(ta, name) >= 0;
            }
            if (ok) continue;
            RigIssue is = base;
            is.kind = RIGCHK_NO_TARGET;
            is.bone = b;
            is.con = k;
            add(out, &n, cap, is);
        }
    }
    for (int d = 0; d < s->rig.driver_count; d++) {
        if (s->rig.drivers[d].object != arm || !rig_driver_error(s, d)) continue;
        RigIssue is = base;
        is.kind = RIGCHK_DRIVER_ERROR;
        is.driver = d;
        is.bone = s->rig.drivers[d].bone[0] ? armature_find_bone(a, s->rig.drivers[d].bone) : -1;
        add(out, &n, cap, is);
    }
    // --- the deformation: weights of each deform bone over the meshes, and the meshes themselves ---
    float* bone_weight = calloc((size_t)(a->bone_count ? a->bone_count : 1), sizeof(float));
    bool any_mesh = false;
    for (int i = 0; i < s->object_count && bone_weight; i++) {
        if (!deformed_by(s, i, arm)) continue;
        any_mesh = true;
        Mesh* m = &s->meshes[s->objects[i].mesh];
        uint8_t* mask = calloc((size_t)(m->vgroup_count ? m->vgroup_count : 1), 1);
        if (!mask) continue;
        rig_deform_group_mask(s, i, arm, mask);
        for (int g = 0; g < m->vgroup_count; g++) {
            int b = armature_find_bone(a, m->vgroups[g].name);
            float total = 0.0f;
            for (uint32_t v = 0; v < m->vert_count; v++) total += m->vgroups[g].w[v];
            if (b >= 0) bone_weight[b] += total;
            if (mask[g]) continue;
            RigIssue is = base;
            is.kind = RIGCHK_ORPHAN_GROUP;
            is.object = i;
            is.group = g;
            is.fixable = true;
            add(out, &n, cap, is);
        }
        uint32_t over, unnormalized;
        weight_counts(m, mask, limit, &over, &unnormalized, -1);
        if (over) {
            RigIssue is = base;
            is.kind = RIGCHK_OVER_LIMIT;
            is.object = i;
            is.count = over;
            is.fixable = true;
            add(out, &n, cap, is);
        }
        if (unnormalized) {
            RigIssue is = base;
            is.kind = RIGCHK_NOT_NORMALIZED;
            is.object = i;
            is.count = unnormalized;
            is.fixable = true;
            add(out, &n, cap, is);
        }
        free(mask);
    }
    for (int b = 0; b < a->bone_count && bone_weight; b++) {
        Bone* bo = &a->bones[b];
        if (!bo->deform) continue;
        RigIssue is = base;
        is.bone = b;
        if (any_mesh && bone_weight[b] > 0.0f && looks_like_control(bo)) {
            is.kind = RIGCHK_CTRL_DEFORMS;
            is.fixable = true;
            add(out, &n, cap, is);
        } else if (any_mesh && bone_weight[b] <= 0.0f) {
            is.kind = RIGCHK_DEF_NO_WEIGHTS;
            is.fixable = true;
            add(out, &n, cap, is);
        }
        float sx = 0, sy = 0, sz = 0;
        for (int r = 0; r < 3; r++) {
            sx += bo->pose.m[r] * bo->pose.m[r];
            sy += bo->pose.m[4 + r] * bo->pose.m[4 + r];
            sz += bo->pose.m[8 + r] * bo->pose.m[8 + r];
        }
        float lo = fminf(sx, fminf(sy, sz)), hi = fmaxf(sx, fmaxf(sy, sz));
        if (lo > 0.0f && sqrtf(hi / lo) > 1.01f) {
            is.kind = RIGCHK_NONUNIFORM_SCALE;
            is.fixable = false;
            add(out, &n, cap, is);
        }
    }
    free(bone_weight);
    qsort(out, (size_t)n, sizeof *out, cmp_issue); // by kind: errors first
    return n;
}

bool rig_check_fix(Scene* s, const RigIssue* is, int limit) {
    if (is->object < 0 || is->object >= s->object_count) return false;
    Object* o = &s->objects[is->object];
    switch (is->kind) {
    case RIGCHK_CTRL_DEFORMS:
    case RIGCHK_DEF_NO_WEIGHTS: {
        Armature* a = object_armature(s, o);
        if (!a || is->bone < 0 || is->bone >= a->bone_count || !a->bones[is->bone].deform) return false;
        a->bones[is->bone].deform = false;
        return true;
    }
    case RIGCHK_OVER_LIMIT:
    case RIGCHK_NOT_NORMALIZED: {
        if (o->type != OBJ_MESH || o->mesh < 0) return false;
        Mesh* m = &s->meshes[o->mesh];
        uint8_t* mask = calloc((size_t)(m->vgroup_count ? m->vgroup_count : 1), 1);
        if (!mask) return false;
        rig_deform_group_mask(s, is->object, o->deform_armature, mask);
        uint32_t changed = is->kind == RIGCHK_OVER_LIMIT ? mesh_weights_limit_total(m, limit, mask, false) : 0;
        changed += mesh_weights_normalize(m, mask, false);
        free(mask);
        return changed > 0;
    }
    case RIGCHK_ORPHAN_GROUP: {
        if (o->type != OBJ_MESH || o->mesh < 0) return false;
        Mesh* m = &s->meshes[o->mesh];
        if (is->group < 0 || is->group >= m->vgroup_count) return false;
        mesh_vgroup_remove(m, is->group);
        return true;
    }
    default: return false;
    }
}

uint32_t rig_check_select_vertices(Scene* s, const RigIssue* is, int limit) {
    if (is->object < 0 || is->object >= s->object_count) return 0;
    Object* o = &s->objects[is->object];
    if (o->type != OBJ_MESH || o->mesh < 0) return 0;
    Mesh* m = &s->meshes[o->mesh];
    uint32_t count = 0;
    if (is->kind == RIGCHK_ORPHAN_GROUP) {
        mesh_select_all(m, false);
        count = mesh_vgroup_select(m, is->group, true);
    } else if (is->kind == RIGCHK_OVER_LIMIT || is->kind == RIGCHK_NOT_NORMALIZED) {
        uint8_t* mask = calloc((size_t)(m->vgroup_count ? m->vgroup_count : 1), 1);
        if (!mask) return 0;
        rig_deform_group_mask(s, is->object, o->deform_armature, mask);
        uint32_t over, unnormalized;
        weight_counts(m, mask, limit, &over, &unnormalized, is->kind);
        count = is->kind == RIGCHK_OVER_LIMIT ? over : unnormalized;
        free(mask);
    }
    m->overlay_dirty = true;
    return count;
}
