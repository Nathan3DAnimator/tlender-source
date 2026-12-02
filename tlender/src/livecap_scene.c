// Live capture and a scene (livecap_scene.h; plan item I15).
#include "livecap_scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "charmap.h"
#include "face_rig.h"
#include "pose_ref.h"
#include "scene.h"
#include "shapekey.h"

static int present_parent(const LiveFrame* f, int b) {
    int p = livecap_bone_parent(b);
    while (p >= 0 && !f->has_bone[p]) {
        // without an upper chest the neck and the shoulders hang from the chest, and so on up
        p = livecap_bone_parent(p);
    }
    return p;
}

static void rig_rest(LiveRig* lr, const Armature* a) {
    for (int b = 0; b < LCB_COUNT; b++) {
        int ab = lr->bone[b];
        if (ab < 0) {
            quat_identity(lr->rest_q[b]);
            lr->rest_head[b] = v3(0, 0, 0);
            continue;
        }
        const Bone* bn = &a->bones[ab];
        quat_from_mat4(bone_rest_matrix(bn->head, bn->tail, bn->roll), lr->rest_q[b]);
        quat_normalize(lr->rest_q[b]);
        lr->rest_head[b] = bn->head;
    }
}

int livecap_source_build(Scene* s, const LiveFrame* f, const char* name, LiveRig* out) {
    memset(out, 0, sizeof *out);
    out->object = -1;
    for (int b = 0; b < LCB_COUNT; b++) out->bone[b] = out->parent[b] = -1;
    if (!f->has_bone[LCB_HIPS] || !f->has_bone[LCB_SPINE] || !f->has_bone[LCB_HEAD]) return -1;
    // the T pose: every bone at the sum of the local positions down to it (the normalized humanoid has no rotation there);
    // parents come before children in the walk below because a parent's head is computed on demand
    vec3 head[LCB_COUNT];
    bool done[LCB_COUNT] = { false };
    for (int pass = 0; pass < LCB_COUNT; pass++) {
        for (int b = 0; b < LCB_COUNT; b++) {
            if (!f->has_bone[b] || done[b]) continue;
            int p = present_parent(f, b);
            if (p >= 0 && !done[p]) continue;
            head[b] = p >= 0 ? v3_add(head[p], f->bone_pos[b]) : f->bone_pos[b];
            out->parent[b] = p;
            done[b] = true;
        }
    }
    int object = scene_add_armature(s, v3(0, 0, 0));
    if (object < 0) return -1;
    scene_rename_object(s, object, name && name[0] ? name : "Captura ao vivo");
    Armature* a = object_armature(s, &s->objects[object]);
    a->bone_count = 0; // the bone a new armature comes with
    a->revision++;
    // the bones in the humanoid's order (the hips first); each points at its child's head, or carries on its parent's
    // direction at a third of its length (the hand, the head, a toe)
    for (int b = 0; b < LCB_COUNT; b++) {
        if (!done[b]) continue;
        vec3 sum = v3(0, 0, 0);
        int kids = 0;
        for (int c = 0; c < LCB_COUNT; c++) {
            if (!done[c] || out->parent[c] != b) continue;
            // the main child: the spine for the hips, the neck for the chest, the middle finger for a hand
            bool main;
            switch (b) {
            case LCB_HIPS: main = c == LCB_SPINE; break;
            case LCB_CHEST: case LCB_UPPER_CHEST: main = c == LCB_NECK || c == LCB_UPPER_CHEST; break;
            case LCB_LEFT_HAND: main = c == LCB_LEFT_MIDDLE_PROXIMAL; break;
            case LCB_RIGHT_HAND: main = c == LCB_RIGHT_MIDDLE_PROXIMAL; break;
            case LCB_HEAD: main = false; break; // the head points up (its children are the eyes and the jaw)
            default: main = true; break;
            }
            if (!main) continue;
            sum = v3_add(sum, head[c]), kids++;
        }
        vec3 tail;
        if (kids) tail = v3_scale(sum, 1.0f / (float)kids);
        else {
            int p = out->parent[b];
            vec3 dir = p >= 0 ? v3_sub(head[b], head[p]) : v3(0, 0, 0.1f);
            float len = v3_len(dir);
            if (b == LCB_HEAD || len < 1e-4f) dir = v3(0, 0, 0.15f), len = 0.15f;
            if (b == LCB_LEFT_FOOT || b == LCB_RIGHT_FOOT) dir = v3(0, -0.4f, 0); // a foot without toes points forward
            tail = v3_add(head[b], v3_scale(dir, (b == LCB_HEAD ? 1.0f : 0.35f)));
        }
        if (v3_len(v3_sub(tail, head[b])) < 0.01f) tail = v3_add(head[b], v3(0, 0, 0.05f));
        out->bone[b] = armature_add_bone(a, livecap_bone_name(b), head[b], tail);
    }
    // the parents once every bone exists (the upper chest comes last in Unity's order, after the neck it carries)
    for (int b = 0; b < LCB_COUNT; b++) {
        int ab = out->bone[b], p = out->parent[b];
        if (ab >= 0 && p >= 0 && out->bone[p] >= 0) armature_set_bone_parent(a, ab, out->bone[p], false);
    }
    a->active = 0;
    armature_update(a);
    CharMap* m = armature_charmap_ensure(a);
    if (m) {
        charmap_clear(m);
        for (int b = 0; b < LCB_COUNT; b++) {
            if (out->bone[b] < 0) continue;
            char vrm[48];
            livecap_bone_vrm_name(b, vrm, sizeof vrm);
            int role = charmap_role_from_vrm(vrm);
            if (role > CR_NONE) charmap_set_role(m, role, livecap_bone_name(b), NULL, 1.0f, CSRC_VRM);
        }
        m->source = CSRC_VRM;
        snprintf(m->convention, sizeof m->convention, "vmc");
        charpose_update(a, m);
    }
    out->object = object;
    rig_rest(out, a);
    return object;
}

bool livecap_source_find(Scene* s, int object, LiveRig* out) {
    memset(out, 0, sizeof *out);
    out->object = -1;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_ARMATURE) return false;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a) return false;
    LiveFrame present;
    livecap_frame_clear(&present);
    for (int b = 0; b < LCB_COUNT; b++) {
        out->bone[b] = -1;
        for (int i = 0; i < a->bone_count; i++)
            if (strcmp(a->bones[i].name, livecap_bone_name(b)) == 0) out->bone[b] = i;
        present.has_bone[b] = out->bone[b] >= 0;
    }
    if (out->bone[LCB_HIPS] < 0 || out->bone[LCB_SPINE] < 0 || out->bone[LCB_HEAD] < 0) return false;
    for (int b = 0; b < LCB_COUNT; b++) out->parent[b] = present.has_bone[b] ? present_parent(&present, b) : -1;
    out->object = object;
    rig_rest(out, a);
    return true;
}

static void quat_rotate(const float q[4], vec3 v, vec3* out) { *out = mat4_mul_dir(mat4_from_quat(q), v); }

void livecap_source_pose(Scene* s, const LiveRig* lr, const LiveFrame* f) {
    if (lr->object < 0 || lr->object >= s->object_count) return;
    Armature* a = object_armature(s, &s->objects[lr->object]);
    if (!a) return;
    for (int b = 0; b < LCB_COUNT; b++) {
        int ab = lr->bone[b];
        if (ab < 0 || ab >= a->bone_count || !f->has_bone[b]) continue;
        Bone* bn = &a->bones[ab];
        // the sender's local rotation L (in the parent's frame, which is the armature's axes in the T pose) as a pose
        // channel: rest^-1 * L * rest; the hips take the avatar's root first
        float L[4], tmp[4], inv[4];
        memcpy(L, f->bone_rot[b], sizeof L);
        if (b == LCB_HIPS && f->has_root) quat_mul(f->root_rot, f->bone_rot[b], L);
        quat_conjugate(lr->rest_q[b], inv);
        quat_mul(inv, L, tmp);
        quat_mul(tmp, lr->rest_q[b], bn->quat);
        quat_normalize(bn->quat);
        if (b == LCB_HIPS) {
            vec3 p = f->bone_pos[b];
            if (f->has_root) {
                vec3 r;
                quat_rotate(f->root_rot, p, &r);
                p = v3_add(f->root_pos, r);
            }
            quat_rotate(inv, v3_sub(p, lr->rest_head[b]), &bn->loc);
        }
    }
    armature_update(a);
}

int livecap_face_count(const Scene* s, int mesh_object) {
    if (mesh_object < 0 || mesh_object >= s->object_count || !object_has_mesh(&s->objects[mesh_object])) return 0;
    const Mesh* m = &s->meshes[s->objects[mesh_object].mesh];
    int n = 0;
    for (int i = 0; i < LC_ARKIT_COUNT; i++)
        if (shapekey_find(m, face_arkit_name(i)) > 0) n++;
    return n;
}

int livecap_face_apply(Scene* s, int mesh_object, const LiveFrame* f) {
    if (mesh_object < 0 || mesh_object >= s->object_count || !object_has_mesh(&s->objects[mesh_object])) return 0;
    Mesh* m = &s->meshes[s->objects[mesh_object].mesh];
    int n = 0;
    for (int i = 0; i < LC_ARKIT_COUNT; i++) {
        if (!f->has_blend[i]) continue;
        int k = shapekey_find(m, face_arkit_name(i));
        if (k <= 0) continue;
        shapekey_set_value(m, k, f->blend[i]);
        n++;
    }
    return n;
}

int livecap_take_bake(Scene* s, const LiveTake* k, const LiveRig* lr, int dst_object, int face_object, int frame_start, int layer,
                      LiveBakeReport* rep) {
    LiveBakeReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    if (!k || k->count < 1 || !(s->fps > 0.0f) || layer < 0 || layer >= s->layer_count) return 0;
    int frames = (int)floor(livetake_seconds(k) * (double)s->fps + 1e-6) + 1;
    int frame_end = frame_start + frames - 1;
    if (s->frame_end < frame_end) s->frame_end = frame_end;
    LiveFrame f;
    Mesh* face = NULL;
    if (face_object >= 0 && face_object < s->object_count && object_has_mesh(&s->objects[face_object]))
        face = &s->meshes[s->objects[face_object].mesh];
    bool body = lr && lr->object >= 0;
    for (int i = 0; i < frames; i++) {
        float frame = (float)(frame_start + i);
        livetake_sample(k, (double)i / (double)s->fps, &f);
        if (body) {
            livecap_source_pose(s, lr, &f);
            for (int b = 0; b < LCB_COUNT; b++) {
                if (lr->bone[b] < 0 || !f.has_bone[b]) continue;
                int got = anim_key_bone(s, lr->object, lr->bone[b], frame, KEY_ROT | (b == LCB_HIPS ? KEY_LOC : 0), layer, 0);
                if (got > 0) rep->source_keys += got;
            }
        }
        if (face) {
            for (int c = 0; c < LC_ARKIT_COUNT; c++) {
                if (!f.has_blend[c] || shapekey_find(face, face_arkit_name(c)) <= 0) continue;
                char path[TL_CURVE_PROP_LEN];
                shapekey_value_path(face_arkit_name(c), path, sizeof path);
                if (anim_key_prop(s, face_object, "", path, f.blend[c], frame, layer) > 0) rep->shape_keys++;
            }
        }
    }
    rep->frames = frames;
    if (body && dst_object >= 0 && dst_object != lr->object) {
        RetargetBakeArgs args;
        memset(&args, 0, sizeof args);
        args.src_object = lr->object, args.dst_object = dst_object;
        args.frame_start = frame_start, args.frame_end = frame_end, args.step = 1;
        args.layer = layer;
        retarget_params_default(&args.params);
        retarget_bake(s, &args, &rep->rt);
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return frames;
}
