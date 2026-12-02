// Mechanical rig presets (mech_rig.h).
#include "mech_rig.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "mesh.h"
#include "rig.h"

const char* mech_preset_name(int preset) {
    static const char* names[MECH_COUNT] = { N_("Pistão"), N_("Engrenagens"), N_("Corrente"), N_("Cabo") };
    return preset >= 0 && preset < MECH_COUNT ? names[preset] : "";
}

const char* mech_preset_description(int preset) {
    static const char* d[MECH_COUNT] = {
        N_("Cilindro e haste que se esticam e giram entre dois controles"),
        N_("Três engrenagens: girar a primeira gira as outras na proporção dos dentes"),
        N_("Elos de corrente ao longo de uma curva com quatro controles"),
        N_("Um tubo flexível ao longo de uma curva com três controles"),
    };
    return preset >= 0 && preset < MECH_COUNT ? d[preset] : "";
}

static const int k_teeth[3] = { 16, 8, 12 };
int mech_gear_teeth(int i) { return i >= 0 && i < 3 ? k_teeth[i] : 0; }
float mech_gear_radius(int i) { return i >= 0 && i < 3 ? 0.0625f * (float)k_teeth[i] : 0.0f; } // module 0.125

// --- Helpers -------------------------------------------------------------------------------------------------------

static int bone(Armature* a, const char* name, vec3 h, vec3 t, const char* parent, bool deform) {
    int b = armature_add_bone(a, name, h, t);
    if (b < 0) return -1;
    a->bones[b].parent = parent ? armature_find_bone(a, parent) : -1;
    a->bones[b].deform = deform;
    return b;
}

static BoneConstraint* add_con(Armature* a, const char* bone_name, int type, const char* target) {
    int b = armature_find_bone(a, bone_name);
    if (b < 0) return NULL;
    int c = bone_constraint_add(&a->bones[b], type);
    if (c < 0) return NULL;
    BoneConstraint* con = &a->bones[b].cons[c];
    if (target) snprintf(con->target, sizeof con->target, "%s", target);
    return con;
}

// A mesh object made from nothing (a plane emptied), named, at the world point `at`.
static int new_mesh_object(Scene* s, const char* name, vec3 at) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    if (o < 0) return -1;
    Mesh* m = &s->meshes[s->objects[o].mesh];
    mesh_free(m);
    mesh_reset(m);
    scene_rename_object(s, o, name);
    return o;
}

// Parents a part to a bone of the rig, keeping it where it is (Blender's Ctrl+P > Bone).
static void parent_to_bone(Scene* s, int part, int arm, const char* bone_name) {
    scene_update_world(s);
    scene_set_parent(s, part, arm, PARENT_BONE, bone_name, PARENT_SET_OBJECT);
}

// A closed cylinder along X from x0 to x1 (radius r, n sides) in the mesh's own space.
static void mesh_cylinder_x(Mesh* m, float x0, float x1, float r, int n) {
    uint32_t base = m->vert_count;
    for (int ring = 0; ring < 2; ring++)
        for (int i = 0; i < n; i++) {
            float t = 2.0f * TL_PI * (float)i / (float)n;
            mesh_add_vert(m, v3(ring ? x1 : x0, r * cosf(t), r * sinf(t)));
        }
    for (int i = 0; i < n; i++) {
        uint32_t a = base + (uint32_t)i, b = base + (uint32_t)((i + 1) % n);
        uint32_t q[4] = { a, b, b + (uint32_t)n, a + (uint32_t)n };
        mesh_add_face(m, q, 4);
    }
    uint32_t cap0[64], cap1[64];
    for (int i = 0; i < n && i < 64; i++) {
        cap0[i] = base + (uint32_t)(n - 1 - i);
        cap1[i] = base + (uint32_t)n + (uint32_t)i;
    }
    mesh_add_face(m, cap0, (uint32_t)n);
    mesh_add_face(m, cap1, (uint32_t)n);
}

// A spur gear of `teeth` teeth (pitch radius rp) in the XZ plane, `thick` along Y, centered on the mesh's origin:
// a star-shaped outline (fans from the center on both faces) and its side.
static void mesh_gear(Mesh* m, int teeth, float rp, float thick) {
    float ro = rp + 0.0625f, ri = rp - 0.075f; // tips and roots (module 0.125)
    int n = teeth * 4;
    uint32_t base = m->vert_count;
    for (int side = 0; side < 2; side++) {
        float y = side ? -thick * 0.5f : thick * 0.5f;
        for (int i = 0; i < n; i++) {
            float t = 2.0f * TL_PI * ((float)i + 0.5f) / (float)n;
            int k = i % 4;
            float r = k == 1 || k == 2 ? ro : ri;
            mesh_add_vert(m, v3(r * cosf(t), y, r * sinf(t)));
        }
    }
    uint32_t c0 = mesh_add_vert(m, v3(0, thick * 0.5f, 0)), c1 = mesh_add_vert(m, v3(0, -thick * 0.5f, 0));
    for (int i = 0; i < n; i++) {
        uint32_t a = base + (uint32_t)i, b = base + (uint32_t)((i + 1) % n);
        uint32_t f0[3] = { c0, b, a }, f1[3] = { c1, a + (uint32_t)n, b + (uint32_t)n };
        mesh_add_face(m, f0, 3);
        mesh_add_face(m, f1, 3);
        uint32_t q[4] = { a, b, b + (uint32_t)n, a + (uint32_t)n };
        mesh_add_face(m, q, 4);
    }
}

// A driver on a bone's rotation channel (quaternion component): expr of var, the twist of `src` about its Y axis.
static void gear_driver(Scene* s, int arm, const char* bone_name, int channel, const char* src, const char* expr) {
    int d = rig_driver_add(s, arm, bone_name, channel, NULL);
    if (d < 0) return;
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "%s", expr);
    DriverVar* v = &dr->vars[0];
    v->type = DVAR_TRANSFORM;
    v->rot_mode = DROT_SWING_TWIST_Y;
    v->t[0].object = arm;
    snprintf(v->t[0].bone, sizeof v->t[0].bone, "%s", src);
    v->t[0].transform = DT_ROT_Y;
    v->t[0].space = DSPACE_TRANSFORM;
}

// --- Presets -------------------------------------------------------------------------------------------------------

static void build_piston(Scene* s, int arm, vec3 at) {
    Armature* a = object_armature(s, &s->objects[arm]);
    bone(a, "CTRL-base", v3(0, 0, 0), v3(0, 0, 0.3f), NULL, false);
    bone(a, "CTRL-end", v3(2, 0, 0), v3(2, 0, 0.3f), NULL, false);
    bone(a, "cylinder", v3(0, 0, 0), v3(1.2f, 0, 0), "CTRL-base", true);
    bone(a, "rod", v3(2, 0, 0), v3(0.8f, 0, 0), "CTRL-end", true);
    add_con(a, "cylinder", CON_DAMPED_TRACK, "CTRL-end");
    add_con(a, "rod", CON_DAMPED_TRACK, "CTRL-base");
    int cyl = new_mesh_object(s, "piston_cylinder", at);
    if (cyl >= 0) {
        Mesh* m = &s->meshes[s->objects[cyl].mesh];
        mesh_cylinder_x(m, 0.0f, 1.2f, 0.16f, 16);
        mesh_cylinder_x(m, -0.08f, 0.0f, 0.22f, 16); // the mount
        mesh_rebuild(m);
        parent_to_bone(s, cyl, arm, "cylinder");
    }
    int rod = new_mesh_object(s, "piston_rod", at);
    if (rod >= 0) {
        Mesh* m = &s->meshes[s->objects[rod].mesh];
        mesh_cylinder_x(m, 0.8f, 2.0f, 0.07f, 12);
        mesh_cylinder_x(m, 2.0f, 2.08f, 0.16f, 16); // the eye
        mesh_rebuild(m);
        parent_to_bone(s, rod, arm, "rod");
    }
}

static void build_gears(Scene* s, int arm, vec3 at) {
    Armature* a = object_armature(s, &s->objects[arm]);
    float x = 0.0f;
    char names[3][16];
    for (int i = 0; i < 3; i++) {
        if (i) x += mech_gear_radius(i - 1) + mech_gear_radius(i);
        snprintf(names[i], sizeof names[i], "gear_%d", i + 1);
        // the bone along -Y: the gear turns about it (its Y axis), in the XZ plane seen from the front
        bone(a, names[i], v3(x, 0, 0), v3(x, -0.4f, 0), NULL, true);
        int g = new_mesh_object(s, names[i], v3_add(at, v3(x, 0, 0)));
        if (g >= 0) {
            Mesh* m = &s->meshes[s->objects[g].mesh];
            mesh_gear(m, k_teeth[i], mech_gear_radius(i), 0.2f);
            mesh_rebuild(m);
            parent_to_bone(s, g, arm, names[i]);
        }
    }
    // the gears in mesh turn the other way, by the teeth ratio; gear 2 and 3 follow gear 1 (2 from 1, 3 from 2: in step)
    for (int i = 1; i < 3; i++) {
        // the half-tooth offset of every other gear meshes the teeth (the angle of one tooth / 2)
        float ratio = (float)k_teeth[0] / (float)k_teeth[i] * (i % 2 ? -1.0f : 1.0f);
        float phase = i % 2 ? TL_PI / (float)k_teeth[i] : 0.0f;
        char ew[96], ey[96];
        snprintf(ew, sizeof ew, "cos((var * %.6g + %.6g) / 2)", ratio, phase);
        snprintf(ey, sizeof ey, "sin((var * %.6g + %.6g) / 2)", ratio, phase);
        gear_driver(s, arm, names[i], CH_ROT_W, names[0], ew);
        gear_driver(s, arm, names[i], CH_ROT_Y, names[0], ey);
    }
}

static void build_chain(Scene* s, int arm, vec3 at, bool cable) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int nb = cable ? 12 : 16, nc = cable ? 3 : 4;
    float len = 3.2f, seg = len / (float)nb;
    const char* pre = cable ? "cable" : "chain";
    char name[32], prev[32] = "";
    for (int i = 0; i < nb; i++) {
        snprintf(name, sizeof name, "%s_%02d", pre, i + 1);
        int b = bone(a, name, v3(seg * (float)i, 0, 0), v3(seg * (float)(i + 1), 0, 0), prev[0] ? prev : NULL, true);
        if (b >= 0 && prev[0]) a->bones[b].connected = true;
        snprintf(prev, sizeof prev, "%s", name);
    }
    char ctrl[4][32];
    const char* list[4];
    for (int k = 0; k < nc; k++) {
        float x = len * (float)k / (float)(nc - 1);
        snprintf(ctrl[k], sizeof ctrl[k], "CTRL-%s_%d", pre, k + 1);
        bone(a, ctrl[k], v3(x, 0, 0), v3(x, 0, 0.3f), NULL, false);
        list[k] = ctrl[k];
    }
    BoneConstraint* sik = add_con(a, prev, CON_SPLINE_IK, NULL);
    if (sik) {
        sik->chain = nb;
        sik->list.use_ctrl_rot = false; // the controls point up: the curve runs through their heads (Catmull-Rom)
        con_list_set(sik, list, nc);
    }
    if (!cable) { // a link per bone, every other one turned 90 degrees about the chain
        for (int i = 0; i < nb; i++) {
            snprintf(name, sizeof name, "chain_link_%02d", i + 1);
            float cx = seg * ((float)i + 0.5f);
            int l = scene_add_primitive(s, PRIM_TORUS, v3_add(at, v3(cx, 0, 0)));
            if (l < 0) continue;
            scene_rename_object(s, l, name);
            Object* o = &s->objects[l];
            o->scale = v3(seg * 0.62f, seg * 0.36f, seg * 0.36f); // the torus lies in XY: an oval link along X
            if (i % 2) o->rot = v3(TL_PI * 0.5f, 0, 0);
            snprintf(prev, sizeof prev, "chain_%02d", i + 1);
            parent_to_bone(s, l, arm, prev);
        }
        return;
    }
    // the cable: a tube of rings along X, each vertex weighted to the two bones around it
    int t = new_mesh_object(s, "cable", at);
    if (t < 0) return;
    Mesh* m = &s->meshes[s->objects[t].mesh];
    int rings = nb * 6 + 1, sides = 10;
    float r = 0.05f;
    for (int i = 0; i < rings; i++) {
        float x = len * (float)i / (float)(rings - 1);
        for (int k = 0; k < sides; k++) {
            float u = 2.0f * TL_PI * (float)k / (float)sides;
            mesh_add_vert(m, v3(x, r * cosf(u), r * sinf(u)));
        }
    }
    for (int i = 0; i + 1 < rings; i++)
        for (int k = 0; k < sides; k++) {
            uint32_t a0 = (uint32_t)(i * sides + k), a1 = (uint32_t)(i * sides + (k + 1) % sides);
            uint32_t q[4] = { a0, a0 + (uint32_t)sides, a1 + (uint32_t)sides, a1 };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    int groups[16];
    for (int b = 0; b < nb; b++) {
        snprintf(name, sizeof name, "cable_%02d", b + 1);
        groups[b] = mesh_vgroup_add(m, name);
    }
    for (int i = 0; i < rings; i++) {
        float f = len * (float)i / (float)(rings - 1) / seg - 0.5f; // the bone centers at 0, 1, 2...
        int b0 = (int)floorf(f);
        float w = f - (float)b0;
        for (int k = 0; k < sides; k++) {
            uint32_t v = (uint32_t)(i * sides + k);
            if (b0 >= 0 && b0 < nb && groups[b0] >= 0) mesh_set_weight(m, groups[b0], v, 1.0f - w);
            if (b0 + 1 >= 0 && b0 + 1 < nb && groups[b0 + 1] >= 0) mesh_set_weight(m, groups[b0 + 1], v, w);
            if (b0 < 0 && groups[0] >= 0) mesh_set_weight(m, groups[0], v, 1.0f);
            if (b0 + 1 >= nb && groups[nb - 1] >= 0) mesh_set_weight(m, groups[nb - 1], v, 1.0f);
        }
    }
    scene_set_parent(s, t, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s->objects[t].deform_armature = arm; // the Armature modifier
    s->objects[t].deform_modifier = true;
}

int scene_add_mech_rig(Scene* s, int preset, vec3 at) {
    if (preset < 0 || preset >= MECH_COUNT) return -1;
    int arm = scene_add_armature(s, at);
    if (arm < 0) return -1;
    Armature* a = object_armature(s, &s->objects[arm]);
    a->bone_count = 0;
    static const char* names[MECH_COUNT] = { "piston_rig", "gears_rig", "chain_rig", "cable_rig" };
    scene_rename_object(s, arm, names[preset]);
    switch (preset) {
    case MECH_PISTON: build_piston(s, arm, at); break;
    case MECH_GEARS: build_gears(s, arm, at); break;
    case MECH_CHAIN: build_chain(s, arm, at, false); break;
    default: build_chain(s, arm, at, true); break;
    }
    armature_update(object_armature(s, &s->objects[arm]));
    rig_invalidate(s);
    scene_update_world(s);
    return arm;
}
