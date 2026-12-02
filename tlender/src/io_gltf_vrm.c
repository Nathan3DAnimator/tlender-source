// VRM spring bones in glTF (io_gltf_internal.h): VRMC_springBone (VRM 1.0) and the secondaryAnimation of the VRM
// extension (VRM 0.x) become the Bone Simulation of the imported bones, and back. A VRM joint is a point: its spring is
// the segment to the next joint, so the bone at a joint (its tail toward the next joint) simulates as a chain with that
// joint's settings; the last joint of a VRM 1.0 spring is only a tail. The colliders (spheres and capsules on nodes)
// become collider bones: the bone of the node itself when the shape is its capsule, else a helper bone under it.
//
// The solvers differ (VRM: constant pulls added to a Verlet step at the app's frame rate; Tlender: a pull toward the
// animated pose as a fraction per frame at 24 fps), so the settings are converted to give the same equilibrium and the
// same frequency at VRM_FPS: the stiffness and the gravity both add stiffness * dt (gravityPower * dt) to the tail's
// motion each frame, an acceleration of VRM_FPS * stiffness (m/s^2); the bone's pull alpha per 24 fps frame has the
// angular frequency 24 * sqrt(alpha), so alpha = VRM_FPS * stiffness / (24^2 * length); the gravity factor is
// VRM_FPS * gravityPower / 9.81; dragForce is the speed lost per VRM frame.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "charmap.h"
#include "i18n.h"
#include "io_gltf_internal.h"
#include "mesh.h"
#include "rigphys_settings.h"
#include "scene.h"

#define VRM_FPS 60.0f
#define VRM_G 9.81f

void gltf_vrm_joint_default(VrmJoint* j) {
    memset(j, 0, sizeof *j);
    j->stiffness = 1.0f;
    j->gravity_dir[1] = -1.0f;
    j->drag = 0.5f;
}

void gltf_vrm_joint_to_dynamics(const VrmJoint* j, float length, BoneDynamics* d) {
    float influence = d->influence;
    bone_dynamics_defaults(d);
    d->influence = influence;
    d->enabled = true;
    d->mode = BSIM_CHAIN;
    float len = length > 1e-6f ? length : 1e-6f;
    float alpha = VRM_FPS * fmaxf(j->stiffness, 0) / (24.0f * 24.0f * len);
    d->stiffness = alpha < 1.0f ? alpha : 1.0f;
    // the gravity of the scene points down: the downward part of the VRM's direction (glTF is +Y up)
    float gl = sqrtf(j->gravity_dir[0] * j->gravity_dir[0] + j->gravity_dir[1] * j->gravity_dir[1] + j->gravity_dir[2] * j->gravity_dir[2]);
    float down = gl > 1e-9f ? -j->gravity_dir[1] / gl : 1.0f;
    d->gravity = VRM_FPS * j->gravity_power * (down > 0 ? down : 0) / VRM_G;
    float keep = 1.0f - fminf(fmaxf(j->drag, 0), 1);
    d->damping = 1.0f - powf(keep, VRM_FPS / 24.0f);
    d->drag = 0;
    d->inertia = 1.0f;
    d->angle_limit = TL_PI; // no cone in VRM
    d->radius = fmaxf(j->hit_radius, 0);
    d->collide_mesh = false; // VRM springs only hit their colliders
    d->collide_bones = true;
}

void gltf_vrm_dynamics_to_joint(const BoneDynamics* d, float length, VrmJoint* j) {
    gltf_vrm_joint_default(j);
    float len = length > 1e-6f ? length : 1e-6f;
    j->stiffness = fmaxf(d->stiffness, 0) * 24.0f * 24.0f * len / VRM_FPS;
    j->gravity_power = fmaxf(d->gravity, 0) * VRM_G / VRM_FPS;
    float keep24 = (1.0f - fminf(fmaxf(d->damping, 0), 1)) * (1.0f - fminf(fmaxf(d->drag, 0), 1));
    j->drag = 1.0f - powf(keep24, 24.0f / VRM_FPS);
    j->hit_radius = fmaxf(d->radius, 0);
}

// --- Import ------------------------------------------------------------------------------------------------------------

typedef struct VrmImp {
    const GltfDoc* d;
    Scene* s;
    const int* node_object;
    const int* node_bone;
    mat4* gw;        // per node: its world matrix in glTF axes (the file's transforms)
    int* parent;     // per node
    int nn;
    int springs, colliders, helper_bones, other_gravity, missing;
} VrmImp;

static float mat_scale(mat4 m) { return cbrtf(fabsf(mat4_det3(m))) + 1e-12f; }

static mat4 node_local(const JsonValue* n) {
    float m[16];
    if (json_get_floats(n, "matrix", m, 16) == 16) {
        mat4 r;
        memcpy(r.m, m, sizeof m);
        return r;
    }
    float t[3] = { 0, 0, 0 }, r[4] = { 0, 0, 0, 1 }, sc[3] = { 1, 1, 1 };
    json_get_floats(n, "translation", t, 3);
    json_get_floats(n, "rotation", r, 4);
    json_get_floats(n, "scale", sc, 3);
    float q[4] = { r[3], r[0], r[1], r[2] };
    quat_normalize(q);
    return gltf_trs(v3(t[0], t[1], t[2]), q, v3(sc[0], sc[1], sc[2]));
}

static bool node_worlds(VrmImp* v) {
    int nn = v->nn;
    v->gw = malloc(sizeof *v->gw * ((size_t)nn + 1));
    v->parent = malloc(sizeof *v->parent * ((size_t)nn + 1));
    int* order = malloc(sizeof *order * ((size_t)nn + 1));
    bool* done = calloc((size_t)nn + 1, 1);
    if (!v->gw || !v->parent || !order || !done) {
        free(order), free(done);
        return false;
    }
    for (int i = 0; i < nn; i++) v->parent[i] = -1;
    for (int i = 0; i < nn; i++) {
        const JsonValue* kids = json_get(gltf_item(v->d->nodes, i), "children");
        for (size_t k = 0; k < json_len(kids); k++) {
            int c = json_int(json_at(kids, k), -1);
            if (c >= 0 && c < nn && c != i && v->parent[c] < 0) v->parent[c] = i;
        }
    }
    // parents first (a cycle in a broken file stays at its local matrix)
    int n = 0;
    for (int pass = 0; pass <= nn && n < nn; pass++)
        for (int i = 0; i < nn; i++)
            if (!done[i] && (v->parent[i] < 0 || done[v->parent[i]])) done[i] = true, order[n++] = i;
    for (int i = 0; i < nn; i++)
        if (!done[i]) order[n++] = i, v->parent[i] = -1;
    for (int k = 0; k < n; k++) {
        int i = order[k];
        mat4 l = node_local(gltf_item(v->d->nodes, i));
        v->gw[i] = v->parent[i] >= 0 ? mat4_mul(v->gw[v->parent[i]], l) : l;
    }
    free(order), free(done);
    return true;
}

static Armature* node_armature(VrmImp* v, int node, int* obj, int* bone) {
    *obj = *bone = -1;
    if (node < 0 || node >= v->nn || v->node_object[node] < 0 || v->node_bone[node] < 0) return NULL;
    *obj = v->node_object[node];
    *bone = v->node_bone[node];
    Armature* a = object_armature(v->s, &v->s->objects[*obj]);
    if (!a || *bone >= a->bone_count) return NULL;
    return a;
}

// A glTF world point (the file's pose) in the armature's rest space, through the bone's frame.
static vec3 rest_point(VrmImp* v, int obj, const Armature* a, int bone, vec3 gp) {
    vec3 w = gltf_loc_in(&gp.x);
    mat4 inv;
    if (!mat4_inverse(mat4_mul(object_matrix(&v->s->objects[obj]), a->bones[bone].pose), &inv)) inv = mat4_identity();
    return mat4_mul_point(a->bones[bone].rest, mat4_mul_point(inv, w));
}

static float bone_world_length(VrmImp* v, int obj, const Armature* a, int b) {
    float len = a->bones[b].length > 0 ? a->bones[b].length : v3_len(v3_sub(a->bones[b].tail, a->bones[b].head));
    return len * mat_scale(object_matrix(&v->s->objects[obj]));
}

// A leaf bone no mesh is weighted to: its tail can move (it changes nothing but its own capsule).
static bool free_leaf(const Scene* s, const Armature* a, int b) {
    for (int k = 0; k < a->bone_count; k++)
        if (a->bones[k].parent == b) return false;
    for (int m = 0; m < s->mesh_cap; m++)
        if (s->meshes[m].used && mesh_vgroup_find(&s->meshes[m], a->bones[b].name) >= 0) return false;
    return true;
}

// The collider of a node: a sphere (tail == head) or a capsule, offsets in the node's space (glTF axes), the radius too.
static void make_collider(VrmImp* v, int node, const float off[3], const float tail[3], bool capsule, float radius) {
    int obj, b;
    Armature* a = node_armature(v, node, &obj, &b);
    if (!a) {
        v->missing++;
        return;
    }
    mat4 g = v->gw[node];
    vec3 ho = mat4_mul_point(g, v3(off[0], off[1], off[2]));
    vec3 to = capsule ? mat4_mul_point(g, v3(tail[0], tail[1], tail[2])) : ho;
    vec3 h = rest_point(v, obj, a, b, ho), t = rest_point(v, obj, a, b, to);
    float r = fmaxf(radius, 0) * mat_scale(g) / mat_scale(object_matrix(&v->s->objects[obj]));
    Bone* bo = &a->bones[b];
    float blen = v3_len(v3_sub(bo->tail, bo->head)), clen = v3_len(v3_sub(t, h));
    float eps = fmaxf(1e-5f, 1e-3f * fmaxf(r, fmaxf(blen, clen)));
    vec3 bdir = blen > 1e-9f ? v3_scale(v3_sub(bo->tail, bo->head), 1.0f / blen) : v3(0, 0, 1);
    bool sphere = !capsule || clen < 0.02f * r;
    int use = -1;
    if (v3_len(v3_sub(h, bo->head)) < eps) { // on the node's head: maybe the bone's own capsule
        bool leaf = free_leaf(v->s, a, b);
        if (sphere && (blen <= 0.05f * r || leaf)) {
            if (blen > 0.05f * r) bo->tail = v3_add(bo->head, v3_scale(bdir, 0.01f * fmaxf(r, 1e-3f)));
            use = b;
        } else if (!sphere && v3_len(v3_sub(t, bo->tail)) < eps) {
            use = b;
        } else if (!sphere && leaf && v3_dot(v3_scale(v3_sub(t, h), 1.0f / clen), bdir) > cosf(TL_DEG2RAD(1))) {
            bo->tail = t;
            use = b;
        }
    }
    if (use < 0) { // a helper bone under the node's bone with the shape
        char name[TL_BONE_NAME_LEN];
        snprintf(name, sizeof name, "%.40s_collider", bo->name);
        for (int k = 1; armature_find_bone(a, name) >= 0 && k < 1000; k++) snprintf(name, sizeof name, "%.40s_collider.%03d", a->bones[b].name, k);
        vec3 tt = sphere ? v3_add(h, v3_scale(bdir, 0.01f * fmaxf(r, 1e-3f))) : t;
        use = armature_add_bone(a, name, h, tt);
        if (use < 0) {
            v->missing++;
            return;
        }
        armature_set_bone_parent(a, use, b, false);
        a->bones[use].deform = false;
        a->bones[use].select = a->bones[use].select_head = a->bones[use].select_tail = false;
        v->helper_bones++;
    }
    BoneDynamics* d = &a->bones[use].dyn;
    if (!d->enabled) d->collider = true;
    d->radius = r;
    a->revision++;
    v->colliders++;
}

static void spring_bone(VrmImp* v, int node, const VrmJoint* j, bool collide, bool center) {
    int obj, b;
    Armature* a = node_armature(v, node, &obj, &b);
    if (!a) {
        v->missing++;
        return;
    }
    Bone* bo = &a->bones[b];
    VrmJoint jj = *j;
    jj.hit_radius = j->hit_radius * mat_scale(v->gw[node]) / mat_scale(object_matrix(&v->s->objects[obj]));
    bool collider = bo->dyn.collider;
    gltf_vrm_joint_to_dynamics(&jj, bone_world_length(v, obj, a, b), &bo->dyn);
    bo->dyn.collider = collider;
    bo->dyn.collide_bones = collide && bo->dyn.radius > 0;
    if (center) bo->dyn.inertia = 0; // VRM's center: the motion of the root does not swing the spring
    a->dyn.enabled = true;
    a->revision++;
    float gl = fabsf(j->gravity_dir[0]) + fabsf(j->gravity_dir[2]);
    if (j->gravity_power > 0 && gl > 1e-3f) v->other_gravity++;
}

static void read_joint_v1(const JsonValue* jv, VrmJoint* j) {
    gltf_vrm_joint_default(j);
    j->hit_radius = (float)json_get_num(jv, "hitRadius", 0);
    j->stiffness = (float)json_get_num(jv, "stiffness", 1);
    j->gravity_power = (float)json_get_num(jv, "gravityPower", 0);
    json_get_floats(jv, "gravityDir", j->gravity_dir, 3);
    j->drag = (float)json_get_num(jv, "dragForce", 0.5);
}

static void import_v1(VrmImp* v, const JsonValue* sb) {
    const JsonValue* cols = json_get(sb, "colliders");
    for (size_t i = 0; i < json_len(cols); i++) {
        const JsonValue* c = json_at(cols, i);
        const JsonValue* shape = json_get(c, "shape");
        const JsonValue* sp = json_get(shape, "sphere");
        const JsonValue* cp = json_get(shape, "capsule");
        float off[3] = { 0, 0, 0 }, tail[3] = { 0, 0, 0 };
        const JsonValue* sh = cp ? cp : sp;
        if (!sh) continue;
        json_get_floats(sh, "offset", off, 3);
        if (cp) json_get_floats(cp, "tail", tail, 3);
        make_collider(v, json_get_int(c, "node", -1), off, tail, cp != NULL, (float)json_get_num(sh, "radius", 0));
    }
    const JsonValue* springs = json_get(sb, "springs");
    for (size_t i = 0; i < json_len(springs); i++) {
        const JsonValue* sp = json_at(springs, i);
        const JsonValue* joints = json_get(sp, "joints");
        bool collide = json_len(json_get(sp, "colliderGroups")) > 0;
        bool center = json_get_int(sp, "center", -1) >= 0;
        size_t nj = json_len(joints);
        for (size_t k = 0; k + 1 < nj; k++) { // the last joint is the tail of the one before
            VrmJoint j;
            read_joint_v1(json_at(joints, k), &j);
            spring_bone(v, json_get_int(json_at(joints, k), "node", -1), &j, collide, center);
        }
        if (nj > 1) v->springs++;
    }
}

// VRM 0.x vectors are Unity's ({x, y, z}, Z reversed by UniVRM's export).
static void read_vec_v0(const JsonValue* o, float out[3]) {
    if (!o) return;
    out[0] = (float)json_get_num(o, "x", out[0]);
    out[1] = (float)json_get_num(o, "y", out[1]);
    out[2] = -(float)json_get_num(o, "z", -out[2]);
}

static void spring_tree_v0(VrmImp* v, int node, const VrmJoint* j, bool collide, bool center, int depth) {
    if (node < 0 || node >= v->nn || depth > 256) return;
    spring_bone(v, node, j, collide, center);
    const JsonValue* kids = json_get(gltf_item(v->d->nodes, node), "children");
    for (size_t k = 0; k < json_len(kids); k++) spring_tree_v0(v, json_int(json_at(kids, k), -1), j, collide, center, depth + 1);
}

static void import_v0(VrmImp* v, const JsonValue* sa) {
    const JsonValue* groups = json_get(sa, "colliderGroups");
    for (size_t i = 0; i < json_len(groups); i++) {
        const JsonValue* g = json_at(groups, i);
        const JsonValue* cs = json_get(g, "colliders");
        for (size_t k = 0; k < json_len(cs); k++) {
            float off[3] = { 0, 0, 0 };
            read_vec_v0(json_get(json_at(cs, k), "offset"), off);
            make_collider(v, json_get_int(g, "node", -1), off, off, false, (float)json_get_num(json_at(cs, k), "radius", 0));
        }
    }
    const JsonValue* bgs = json_get(sa, "boneGroups");
    for (size_t i = 0; i < json_len(bgs); i++) {
        const JsonValue* bg = json_at(bgs, i);
        VrmJoint j;
        gltf_vrm_joint_default(&j);
        j.stiffness = (float)json_get_num(bg, "stiffiness", json_get_num(bg, "stiffness", 1)); // UniVRM's spelling
        j.gravity_power = (float)json_get_num(bg, "gravityPower", 0);
        read_vec_v0(json_get(bg, "gravityDir"), j.gravity_dir);
        j.drag = (float)json_get_num(bg, "dragForce", 0.5);
        j.hit_radius = (float)json_get_num(bg, "hitRadius", 0.02);
        bool collide = json_len(json_get(bg, "colliderGroups")) > 0;
        bool center = json_get_int(bg, "center", -1) >= 0;
        const JsonValue* bones = json_get(bg, "bones");
        for (size_t k = 0; k < json_len(bones); k++) spring_tree_v0(v, json_int(json_at(bones, k), -1), &j, collide, center, 0);
        if (json_len(bones)) v->springs++;
    }
}

// The humanoid map of a VRM (VRM 1.0: VRMC_vrm.humanoid.humanBones, an object of { node }; VRM 0.x:
// VRM.humanoid.humanBones, a list of { bone, node }) becomes the character definition of the armature (charmap.h, plan
// item AM1). Only with the pose and motion tools on (Preferences > Animation): off, the import is what it always was.
static void vrm_human_bone(Scene* s, const int* node_object, const int* node_bone, int nn, const char* name, int node, int* mapped) {
    int role = charmap_role_from_vrm(name);
    if (role == CR_NONE || node < 0 || node >= nn || node_object[node] < 0 || node_bone[node] < 0) return;
    Armature* a = object_armature(s, &s->objects[node_object[node]]);
    if (!a || node_bone[node] >= a->bone_count) return;
    CharMap* m = armature_charmap_ensure(a);
    if (!m) return;
    charmap_set_role(m, role, a->bones[node_bone[node]].name, "", 1.0f, CSRC_VRM);
    m->source = CSRC_VRM;
    snprintf(m->convention, sizeof m->convention, "vrm");
    (*mapped)++;
}

static int vrm_humanoid(const GltfDoc* d, Scene* s, const int* node_object, const int* node_bone, const JsonValue* ext) {
    const JsonValue* h1 = json_get(json_get(json_get(ext, "VRMC_vrm"), "humanoid"), "humanBones");
    const JsonValue* h0 = json_get(json_get(json_get(ext, "VRM"), "humanoid"), "humanBones");
    int nn = (int)json_len(d->nodes), mapped = 0;
    if (h1 && h1->type == JSON_OBJECT) {
        for (uint32_t i = 0; i < h1->count; i++)
            vrm_human_bone(s, node_object, node_bone, nn, h1->members[i].key, json_get_int(&h1->members[i].value, "node", -1), &mapped);
    } else if (h0 && h0->type == JSON_ARRAY) {
        for (size_t i = 0; i < json_len(h0); i++) {
            const JsonValue* it = json_at(h0, i);
            vrm_human_bone(s, node_object, node_bone, nn, json_get_str(it, "bone", ""), json_get_int(it, "node", -1), &mapped);
        }
    }
    for (int i = 0; mapped && i < s->armature_cap; i++) {
        CharMap* m = s->armatures[i].used ? s->armatures[i].charmap : NULL;
        if (!m || m->source != CSRC_VRM) continue;
        // a VRM without upperChest: its chest is the bone the arms hang from
        if (!m->roles[CR_CHEST].bone[0] && m->roles[CR_SPINE2].bone[0]) {
            m->roles[CR_CHEST] = m->roles[CR_SPINE2];
            memset(&m->roles[CR_SPINE2], 0, sizeof m->roles[CR_SPINE2]);
        }
        charmap_update_class(m);
    }
    return mapped;
}

int gltf_vrm_import(const GltfDoc* d, Scene* s, const int* node_object, const int* node_bone, IoReport* rep) {
    const JsonValue* ext = json_get(d->root, "extensions");
    if (posemotion_enabled()) {
        int roles = vrm_humanoid(d, s, node_object, node_bone, ext);
        if (roles && rep) io_report_warn(rep, TR("Mapa humanoid do VRM lido: %d papéis na definição de personagem"), roles);
    }
    const JsonValue* sb = json_get(ext, "VRMC_springBone");
    const JsonValue* sa = json_get(json_get(ext, "VRM"), "secondaryAnimation");
    if (!sb && !sa) return 0;
    VrmImp v;
    memset(&v, 0, sizeof v);
    v.d = d;
    v.s = s;
    v.node_object = node_object;
    v.node_bone = node_bone;
    v.nn = (int)json_len(d->nodes);
    if (!node_worlds(&v)) {
        free(v.gw), free(v.parent);
        return 0;
    }
    scene_update_world(s);
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) armature_update(&s->armatures[i]);
    if (sb) import_v1(&v, sb); // VRM 1.0 wins when a file has both
    else import_v0(&v, sa);
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) armature_update(&s->armatures[i]);
    if (rep) {
        if (v.springs) io_report_warn(rep, TR("%d spring bones do VRM viraram simulação de ossos (%d colisores)"), v.springs, v.colliders);
        if (v.helper_bones) io_report_warn(rep, TR("%d ossos colisores criados para as esferas e cápsulas do VRM"), v.helper_bones);
        if (v.other_gravity) io_report_warn(rep, TR("%d spring bones com a gravidade de lado: só a parte para baixo"), v.other_gravity);
        if (v.missing) io_report_warn(rep, TR("%d juntas ou colisores do VRM fora dos ossos (ignorados)"), v.missing);
    }
    free(v.gw), free(v.parent);
    return v.springs;
}
