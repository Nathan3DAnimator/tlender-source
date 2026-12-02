// Ghosts of the deformed mesh and the editable motion path (anim_trail.h).
#include "anim_trail.h"
#include "animprop.h"
#include "anim.h"
#include "rig.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// --- The scene's transforms ---------------------------------------------------------------------------------------------

// Every animated property (a CH_PROP curve of an object's layers or of the scene's action): fn gets its value's place.
typedef void (*PropVisit)(Scene* s, int owner, const FCurve* c, void* user);
static void each_prop_curve(Scene* s, PropVisit fn, void* user) {
    for (int i = 0; i < s->object_count; i++)
        for (int l = 0; l < s->layer_count; l++) {
            const Action* a = scene_action_c(s, s->objects[i].layer_action[l]);
            for (int c = 0; a && c < a->curve_count; c++)
                if (a->curves[c].channel == CH_PROP) fn(s, i, &a->curves[c], user);
        }
    const Action* sa = scene_action_c(s, s->scene_anim_action);
    for (int c = 0; sa && c < sa->curve_count; c++)
        if (sa->curves[c].channel == CH_PROP) fn(s, TL_OWNER_SCENE, &sa->curves[c], user);
}

typedef struct PropIo {
    float* v;
    int n, cap;
    bool write;
} PropIo;

static void prop_io(Scene* s, int owner, const FCurve* c, void* user) {
    PropIo* io = user;
    float* p = owner >= 0 ? rig_channel_ptr(s, owner, c->bone, CH_PROP, c->prop) : NULL;
    AnimPropRef r;
    bool typed = !p && !c->bone[0] && animprop_resolve(s, owner, c->prop, &r);
    if (!p && !typed) return;
    if (!io->write) {
        if (io->v && io->n < io->cap) io->v[io->n] = p ? *p : animprop_get(&r);
    } else if (io->n < io->cap) {
        if (p) *p = io->v[io->n];
        else animprop_set(s, &r, io->v[io->n]);
    }
    io->n++;
}

bool anim_state_save(const Scene* s, AnimStateSave* st) {
    { // the animated properties: counted, then read
        PropIo io = { NULL, 0, 0, false };
        each_prop_curve((Scene*)s, prop_io, &io);
        st->prop_count = io.n;
        st->props = malloc(sizeof(float) * (size_t)(io.n ? io.n : 1));
        if (!st->props) return false;
        PropIo rd = { st->props, 0, io.n, false };
        each_prop_curve((Scene*)s, prop_io, &rd);
    }
    int bones = 0;
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) bones += s->armatures[i].bone_count;
    st->obj = malloc(sizeof *st->obj * 9 * (size_t)(s->object_count ? s->object_count : 1));
    st->bone = malloc(sizeof *st->bone * 10 * (size_t)(bones ? bones : 1));
    if (!st->obj || !st->bone) {
        free(st->obj);
        free(st->bone);
        free(st->props);
        st->obj = st->bone = st->props = NULL;
        return false;
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        float* v = &st->obj[i * 9];
        v[0] = o->loc.x, v[1] = o->loc.y, v[2] = o->loc.z, v[3] = o->rot.x, v[4] = o->rot.y, v[5] = o->rot.z;
        v[6] = o->scale.x, v[7] = o->scale.y, v[8] = o->scale.z;
    }
    int k = 0;
    for (int i = 0; i < s->armature_cap; i++) {
        if (!s->armatures[i].used) continue;
        for (int b = 0; b < s->armatures[i].bone_count; b++, k++) {
            const Bone* bone = &s->armatures[i].bones[b];
            float* v = &st->bone[k * 10];
            v[0] = bone->loc.x, v[1] = bone->loc.y, v[2] = bone->loc.z;
            v[3] = bone->scale.x, v[4] = bone->scale.y, v[5] = bone->scale.z;
            memcpy(&v[6], bone->quat, sizeof bone->quat);
        }
    }
    return true;
}

void anim_state_restore(Scene* s, AnimStateSave* st) {
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        const float* v = &st->obj[i * 9];
        o->loc = v3(v[0], v[1], v[2]);
        o->rot = v3(v[3], v[4], v[5]);
        o->scale = v3(v[6], v[7], v[8]);
    }
    int k = 0;
    for (int i = 0; i < s->armature_cap; i++) {
        if (!s->armatures[i].used) continue;
        for (int b = 0; b < s->armatures[i].bone_count; b++, k++) {
            Bone* bone = &s->armatures[i].bones[b];
            const float* v = &st->bone[k * 10];
            bone->loc = v3(v[0], v[1], v[2]);
            bone->scale = v3(v[3], v[4], v[5]);
            memcpy(bone->quat, &v[6], sizeof bone->quat);
        }
    }
    PropIo wr = { st->props, 0, st->prop_count, true }; // the properties as they were (unkeyed edits survive)
    if (st->props) each_prop_curve(s, prop_io, &wr);
    animprop_flush(s);
    free(st->obj);
    free(st->bone);
    free(st->props);
    st->obj = st->bone = st->props = NULL;
    scene_update_world(s);
}

// --- Mesh ghosts --------------------------------------------------------------------------------------------------------

void mesh_ghosts_free(MeshGhosts* g) {
    for (int i = 0; i < g->count; i++) free(g->ghosts[i].tri);
    free(g->ghosts);
    memset(g, 0, sizeof *g);
}

int mesh_ghost_objects(const Scene* s, int object, int* out, int cap) {
    if (object < 0 || object >= s->object_count) return 0;
    const Object* o = &s->objects[object];
    int n = 0;
    if (o->type == OBJ_MESH && o->mesh >= 0) {
        if (n < cap) out[n++] = object;
        return n;
    }
    if (o->type != OBJ_ARMATURE) return 0;
    for (int i = 0; i < s->object_count && n < cap; i++) {
        const Object* m = &s->objects[i];
        if (m->type != OBJ_MESH || m->mesh < 0) continue;
        if (object_deform_armature(s, m) == object || m->parent == object) out[n++] = i;
    }
    return n;
}

static int mesh_tri_count(const Mesh* m) {
    int n = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_size[f] >= 3) n += (int)m->face_size[f] - 2;
    return n;
}

bool mesh_ghosts_build(Scene* s, int object, const int* frames, int n, int max_tris, int skip_deform, MeshGhosts* out) {
    memset(out, 0, sizeof *out);
    out->stride = 1;
    int objs[64];
    int no = mesh_ghost_objects(s, object, objs, 64);
    if (!no || n <= 0) return false;
    int total = 0;
    for (int i = 0; i < no; i++) {
        const Mesh* m = object_eval_mesh(s, &s->objects[objs[i]]);
        if (m) total += mesh_tri_count(m);
    }
    if (!total) return false;
    if (max_tris > 0 && total > max_tris) out->stride = (total + max_tris - 1) / max_tris;
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return false;
    out->ghosts = calloc((size_t)n, sizeof *out->ghosts);
    bool ok = out->ghosts != NULL;
    for (int g = 0; ok && g < n; g++) {
        anim_evaluate_scene(s, (float)frames[g]);
        scene_evaluate(s, skip_deform);
        MeshGhost* gh = &out->ghosts[g];
        gh->frame = frames[g];
        gh->tri = malloc(sizeof *gh->tri * 3 * (size_t)(total / out->stride + no + 1));
        if (!gh->tri) {
            ok = false;
            break;
        }
        out->count = g + 1;
        int t = 0; // triangle counter across the meshes: every stride-th one is kept
        for (int i = 0; i < no; i++) {
            const Object* o = &s->objects[objs[i]];
            const Mesh* m = object_eval_mesh(s, o);
            if (!m) continue;
            mat4 world = object_matrix(o);
            for (uint32_t f = 0; f < m->face_count; f++) {
                uint32_t fs = m->face_start[f], fn = m->face_size[f];
                for (uint32_t c = 2; c < fn; c++, t++) {
                    if (t % out->stride) continue;
                    vec3* tri = &gh->tri[gh->tri_count * 3];
                    tri[0] = mat4_mul_point(world, m->co[m->loops[fs]]);
                    tri[1] = mat4_mul_point(world, m->co[m->loops[fs + c - 1]]);
                    tri[2] = mat4_mul_point(world, m->co[m->loops[fs + c]]);
                    gh->tri_count++;
                }
            }
        }
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    scene_evaluate(s, skip_deform);
    if (!ok) mesh_ghosts_free(out);
    return ok;
}

// --- Editable motion path ---------------------------------------------------------------------------------------------

vec3 motion_trail_point(const Scene* s, int object, int bone) {
    const Object* o = &s->objects[object];
    if (bone < 0) return object_world_pos(o);
    const Armature* a = object_armature_c(s, o);
    if (!a || bone >= a->bone_count) return object_world_pos(o);
    return mat4_mul_point(object_matrix(o), bone_pose_tail(&a->bones[bone]));
}

static bool bone_can_move(const Armature* a, int bone) {
    const Bone* b = &a->bones[bone];
    if (b->connected && b->parent >= 0) return false;
    return !(b->lock_loc[0] && b->lock_loc[1] && b->lock_loc[2]);
}

int motion_trail_move_key(Scene* s, int object, int bone, int frame, vec3 world, int layer) {
    if (object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count) return TRAIL_MOVE_NONE;
    Object* o = &s->objects[object];
    Armature* a = bone >= 0 ? anim_object_armature(s, object) : NULL;
    if (bone >= 0 && (!a || bone >= a->bone_count)) return TRAIL_MOVE_NONE;
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return TRAIL_MOVE_NONE;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    int result = TRAIL_MOVE_NONE, keyed = 0;
    mat4 inv;
    if (bone < 0) {
        // world position = parent_mat * loc: the location that puts the origin on the position
        if (mat4_inverse(o->parent_mat, &inv)) {
            o->loc = mat4_mul_point(inv, world);
            keyed = anim_key_object(s, object, (float)frame, KEY_LOC, layer, 0);
            if (keyed > 0) result = TRAIL_MOVE_LOCATION;
        }
    } else if (mat4_inverse(object_matrix(o), &inv)) {
        Bone* b = &a->bones[bone];
        vec3 target = mat4_mul_point(inv, world); // armature space
        vec3 head = bone_pose_head(b), tail = bone_pose_tail(b);
        mat4 pose = b->pose;
        if (bone_can_move(a, bone)) {
            pose = mat4_mul(mat4_translate(v3_sub(target, tail)), pose);
            armature_set_pose_matrix(a, bone, pose);
            keyed = anim_key_bone(s, object, bone, (float)frame, KEY_LOC, layer, 0);
            if (keyed > 0) result = TRAIL_MOVE_LOCATION;
        } else if (v3_len(v3_sub(target, head)) > 1e-6f && v3_len(v3_sub(tail, head)) > 1e-6f) {
            float q[4];
            quat_between(v3_sub(tail, head), v3_sub(target, head), q);
            mat4 turn = mat4_mul(mat4_translate(head), mat4_mul(mat4_from_quat(q), mat4_translate(v3(-head.x, -head.y, -head.z))));
            armature_set_pose_matrix(a, bone, mat4_mul(turn, pose));
            keyed = anim_key_bone(s, object, bone, (float)frame, KEY_ROT, layer, 0);
            if (keyed > 0) result = TRAIL_MOVE_ROTATION;
        }
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    if (result != TRAIL_MOVE_NONE) { // the moved target shows its keys (the saved transform was the old curve's)
        anim_evaluate_object(s, object, (float)s->frame_current);
        scene_update_world(s);
    }
    return result;
}
