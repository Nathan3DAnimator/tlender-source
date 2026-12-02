// Rigid body operators without UI (rigidbody_ops.h): Blender's Object > Rigid Body menu, chains and the presets.
#include "rigidbody_ops.h"

#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "mesh.h"
#include "rb_math.h"
#include "rigidbody.h"
#include "scene.h"
#include "sim.h"

static bool can_have_body(const Object* o) { return object_has_mesh(o); }

int rigid_ops_add(Scene* s, int type) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !can_have_body(o)) continue;
        if (o->rigid.type != RB_NONE) {
            o->rigid.type = (uint8_t)type; // Blender changes the type of the ones that have a body
            o->rigid.enabled = type == RB_ACTIVE;
        } else {
            rigid_body_defaults(&o->rigid, type);
        }
        n++;
    }
    if (n) {
        s->rigid.enabled = true;
        s->rigid.revision++;
    }
    return n;
}

int rigid_ops_remove(Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || o->rigid.type == RB_NONE) continue;
        o->rigid.type = RB_NONE;
        n++;
        for (int k = s->rigid.constraint_count - 1; k >= 0; k--) {
            const RigidConstraint* c = &s->rigid.constraints[k];
            if (c->object1 == i || c->object2 == i) rigid_constraint_remove(s, k);
        }
    }
    if (n) s->rigid.revision++;
    return n;
}

int rigid_ops_set_shape(Scene* s, int shape) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || o->rigid.type == RB_NONE) continue;
        o->rigid.shape = (uint8_t)shape;
        n++;
    }
    return n;
}

// Blender's RB_MATERIAL_DENSITY_TABLE (kg/m^3), with Custom first.
static const struct {
    const char* name;
    float density;
} DENSITIES[] = {
    { N_("Personalizada"), 1.0f },      { N_("Ar"), 1.0f },                    { N_("Acrílico"), 1400.0f },
    { N_("Asfalto (britado)"), 721.0f }, { N_("Casca de árvore"), 240.0f },     { N_("Grãos (cacau)"), 593.0f },
    { N_("Grãos (soja)"), 721.0f },     { N_("Tijolo (prensado)"), 2400.0f },  { N_("Tijolo (comum)"), 2000.0f },
    { N_("Tijolo (macio)"), 1600.0f },  { N_("Latão"), 8216.0f },              { N_("Bronze"), 8860.0f },
    { N_("Carbono (sólido)"), 2146.0f }, { N_("Papelão"), 689.0f },            { N_("Ferro fundido"), 7150.0f },
    { N_("Giz (sólido)"), 2499.0f },    { N_("Concreto"), 2320.0f },           { N_("Carvão"), 208.0f },
    { N_("Cortiça"), 240.0f },          { N_("Cobre"), 8933.0f },              { N_("Lixo"), 481.0f },
    { N_("Vidro (quebrado)"), 1940.0f }, { N_("Vidro (sólido)"), 2190.0f },    { N_("Ouro"), 19282.0f },
    { N_("Granito (quebrado)"), 1650.0f }, { N_("Granito (sólido)"), 2691.0f }, { N_("Cascalho"), 2780.0f },
    { N_("Gelo (moído)"), 593.0f },     { N_("Gelo (sólido)"), 919.0f },       { N_("Ferro"), 7874.0f },
    { N_("Chumbo"), 11342.0f },         { N_("Calcário (quebrado)"), 1554.0f }, { N_("Calcário (sólido)"), 2611.0f },
    { N_("Mármore (quebrado)"), 1570.0f }, { N_("Mármore (sólido)"), 2563.0f }, { N_("Papel"), 1201.0f },
    { N_("Amendoim (sem casca)"), 641.0f }, { N_("Amendoim (com casca)"), 272.0f }, { N_("Gesso"), 849.0f },
    { N_("Plástico"), 1200.0f },        { N_("Poliestireno"), 1050.0f },       { N_("Borracha"), 1522.0f },
    { N_("Prata"), 10501.0f },          { N_("Aço"), 7860.0f },                { N_("Pedra"), 2515.0f },
    { N_("Pedra (britada)"), 1602.0f }, { N_("Madeira"), 610.0f },
};

int rigid_density_count(void) { return (int)(sizeof DENSITIES / sizeof DENSITIES[0]); }
const char* rigid_density_name(int i) { return i >= 0 && i < rigid_density_count() ? DENSITIES[i].name : ""; }
float rigid_density_value(int i) { return i >= 0 && i < rigid_density_count() ? DENSITIES[i].density : 1.0f; }

int rigid_ops_calc_mass(Scene* s, float density) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || o->rigid.type == RB_NONE) continue;
        float v = rigid_shape_volume(s, i);
        if (v <= 0.0f) continue;
        o->rigid.mass = density * v;
        o->rigid.density = density;
        n++;
    }
    return n;
}

int rigid_ops_copy_from_active(Scene* s) {
    if (s->active < 0 || s->active >= s->object_count) return 0;
    const RigidBodySettings src = s->objects[s->active].rigid;
    if (src.type == RB_NONE) return 0;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || i == s->active || !can_have_body(o)) continue;
        o->rigid = src;
        n++;
    }
    return n;
}

static vec3 world_pos(const Scene* s, int i) { return mat4_mul_point(rigid_object_rest_matrix(s, i), v3(0, 0, 0)); }

static int add_constraint_empty(Scene* s, int type, int a, int b, vec3 at) {
    Object* e = scene_new_object(s, OBJ_EMPTY, "Constraint", at);
    if (!e) return -1;
    e->empty_size = 0.5f;
    int ei = s->object_count - 1;
    int k = rigid_constraint_add(s, type, a, b, mat4_translate(at));
    if (k < 0) return -1;
    s->rigid.constraints[k].owner = ei;
    return k;
}

int rigid_ops_connect(Scene* s, int type, int pivot, int pattern) {
    int act = s->active;
    if (act < 0 || act >= s->object_count || s->objects[act].rigid.type == RB_NONE) return 0;
    int* sel = malloc(sizeof(int) * (size_t)(s->object_count + 1));
    if (!sel) return 0;
    int ns = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && i != act && s->objects[i].rigid.type != RB_NONE) sel[ns++] = i;
    int n = 0, count = s->object_count;
    int prev = act;
    for (int k = 0; k < ns; k++) {
        int other;
        if (pattern == 1) { // the nearest one not connected yet, from the last one
            int best = -1;
            float bd = FLT_MAX;
            vec3 p = world_pos(s, prev);
            for (int q = 0; q < ns; q++) {
                if (sel[q] < 0) continue;
                float d = v3_len(v3_sub(world_pos(s, sel[q]), p));
                if (d < bd) bd = d, best = q;
            }
            if (best < 0) break;
            other = sel[best];
            sel[best] = -1;
        } else {
            other = sel[k];
        }
        int a = pattern == 1 ? prev : act;
        vec3 pa = world_pos(s, a), pb = world_pos(s, other);
        vec3 at = pivot == 1 ? pa : (pivot == 2 ? pb : v3_scale(v3_add(pa, pb), 0.5f));
        if (add_constraint_empty(s, type, a, other, at) >= 0) n++;
        prev = other;
    }
    free(sel);
    // The new empties are not selected (Blender keeps the bodies selected)
    for (int i = count; i < s->object_count; i++) s->objects[i].selected = false;
    return n;
}

int rigid_ops_apply_transform(Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !rigid_object_simulated(s, i)) continue;
        mat4 world = object_matrix(o);
        mat4 rest = rigid_object_rest_matrix(s, i), local = object_local_matrix(o), inv;
        // The parent matrix without the simulation's override, then the transform that gives the world matrix
        if (mat4_inverse(local, &inv)) o->parent_mat = mat4_mul(rest, inv);
        object_set_world_matrix(o, world);
        n++;
    }
    if (n) rigid_reset_cache(s);
    return n;
}

int rigid_ops_bake_to_keys(Scene* s, int start, int end, int step) {
    if (step < 1) step = 1;
    if (end < start) return 0;
    int* objs = malloc(sizeof(int) * (size_t)(s->object_count + 1));
    if (!objs) return 0;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->selected && o->rigid.type == RB_ACTIVE && !o->rigid.kinematic && o->rigid.enabled) objs[n++] = i;
    }
    int frames = (end - start) / step + 1;
    mat4* mats = malloc(sizeof(mat4) * (size_t)(n ? n : 1) * (size_t)frames);
    if (!mats || !n) {
        free(objs);
        free(mats);
        return 0;
    }
    int saved = s->frame_current;
    for (int k = 0; k < frames; k++) {
        int f = start + k * step;
        sim_catch_up(s, f);
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
        scene_evaluate(s, -1);
        for (int j = 0; j < n; j++) mats[(size_t)j * frames + k] = object_matrix(&s->objects[objs[j]]);
    }
    // The keys on the base layer, then no rigid body (the animation moves them now)
    for (int j = 0; j < n; j++) s->objects[objs[j]].rigid.type = RB_NONE;
    rigid_reset_cache(s);
    scene_update_world(s);
    for (int j = 0; j < n; j++) {
        Object* o = &s->objects[objs[j]];
        for (int k = 0; k < frames; k++) {
            object_set_world_matrix(o, mats[(size_t)j * frames + k]);
            anim_key_object(s, objs[j], (float)(start + k * step), KEY_LOC | KEY_ROT, 0, 0);
        }
    }
    s->frame_current = saved;
    anim_evaluate_scene(s, (float)saved);
    scene_update_world(s);
    free(objs);
    free(mats);
    return n;
}

int rigid_constraint_of_owner(const Scene* s, int object) {
    for (int k = 0; k < s->rigid.constraint_count; k++)
        if (s->rigid.constraints[k].owner == object) return k;
    return -1;
}

int rigid_ops_constraint_on(Scene* s, int object, int type) {
    int k = rigid_constraint_of_owner(s, object);
    if (k >= 0) return k;
    k = rigid_constraint_add(s, type, -1, -1, object_matrix(&s->objects[object]));
    if (k >= 0) s->rigid.constraints[k].owner = object;
    return k;
}

void rigid_ops_constraint_off(Scene* s, int object) {
    int k;
    while ((k = rigid_constraint_of_owner(s, object)) >= 0) rigid_constraint_remove(s, k);
}

// --- Chains --------------------------------------------------------------------------------------------------------------
void rigid_chain_defaults(RigidChainSettings* c) {
    memset(c, 0, sizeof *c);
    c->from = v3(0, 0, 4);
    c->to = v3(0, 0, 0);
    c->curve = -1;
    c->links = 0;
    c->link_length = 0.3f;
    c->thickness = 0.04f;
    c->mass = 0.2f;
    c->interlocked = true;
    c->anchor_a = c->anchor_b = -1;
    c->pin_start = true;
}

void rigid_chain_link_mesh(Mesh* m, float length, float width, float thickness) {
    mesh_reset(m);
    float r = 0.5f * thickness, a = 0.5f * (length - thickness), b = 0.5f * (width - thickness);
    if (b < r) b = r;
    if (a < b) a = b;
    float st = a - b; // half of the straight part
    // The centre line sampled by angle around the middle (so a Compound of it splits exactly into capsules: one
    // ring of the tube in every direction, rigidbody.c), counter-clockwise in the XZ plane
    enum { SAMPLES = 32, TUBE = 8 };
    vec3 cen[SAMPLES], tan[SAMPLES];
    int nc = SAMPLES;
    for (int k = 0; k < SAMPLES; k++) {
        float th = -TL_PI + ((float)(SAMPLES - 1 - k) + 0.5f) * 2.0f * TL_PI / (float)SAMPLES;
        float dx = sinf(th), dz = cosf(th), t = fabsf(dx) > 1e-6f ? b / fabsf(dx) : FLT_MAX;
        if (!(t * fabsf(dz) <= st)) { // the cap around (0, +-st) of radius b
            float cz = dz >= 0.0f ? st : -st, dc = dz * cz;
            t = dc + sqrtf(rb_maxf(dc * dc - cz * cz + b * b, 0.0f));
        }
        cen[k] = v3(t * dx, 0.0f, t * dz);
    }
    for (int k = 0; k < SAMPLES; k++) tan[k] = v3_norm(v3_sub(cen[(k + 1) % SAMPLES], cen[(k + SAMPLES - 1) % SAMPLES]));
    for (int i = 0; i < nc; i++) {
        vec3 n = v3_norm(v3(tan[i].z, 0.0f, -tan[i].x)); // outward in the plane
        if (v3_dot(n, cen[i]) < 0.0f) n = v3_scale(n, -1.0f);
        for (int j = 0; j < TUBE; j++) {
            float p = 2.0f * TL_PI * (float)j / (float)TUBE;
            mesh_add_vert(m, v3_add(cen[i], v3_add(v3_scale(n, r * cosf(p)), v3(0, r * sinf(p), 0))));
        }
    }
    for (int i = 0; i < nc; i++) {
        int i1 = (i + 1) % nc;
        for (int j = 0; j < TUBE; j++) {
            int j1 = (j + 1) % TUBE;
            uint32_t q[4] = { (uint32_t)(i * TUBE + j), (uint32_t)(i1 * TUBE + j), (uint32_t)(i1 * TUBE + j1), (uint32_t)(i * TUBE + j1) };
            mesh_add_face(m, q, 4);
        }
    }
    mesh_rebuild(m);
}

// Points along the chain's path (from -> to, or the curve) every `step` metres: positions and directions.
static int chain_path(const Scene* s, const RigidChainSettings* c, float step, vec3* pos, vec3* dir, int cap) {
    vec3 pts[1024];
    int np = 0;
    const Object* co = c->curve >= 0 && c->curve < s->object_count ? &s->objects[c->curve] : NULL;
    const Curve* cu = co ? object_curve_c(s, co) : NULL;
    if (cu) {
        static CurveFrame fr[1024];
        int n = curve_spline_frames(cu, 0, fr, 1024);
        mat4 m = object_matrix(co);
        for (int i = 0; i < n && np < 1024; i++) pts[np++] = mat4_mul_point(m, fr[i].pos);
    }
    if (np < 2) {
        pts[0] = c->from;
        pts[1] = c->to;
        np = 2;
    }
    int n = 0;
    float carry = 0.0f; // distance into the current segment of the next point
    for (int i = 0; i + 1 < np && n < cap; i++) {
        vec3 a = pts[i], d = v3_sub(pts[i + 1], a);
        float L = v3_len(d);
        if (L < 1e-6f) continue;
        vec3 u = v3_scale(d, 1.0f / L);
        while (carry <= L && n < cap) {
            pos[n] = v3_add(a, v3_scale(u, carry));
            dir[n] = u;
            n++;
            carry += step;
        }
        carry -= L;
    }
    return n;
}

// Where the segment p -> q leaves the box (p inside it): its parameter (0 when p is outside)
static float box_exit(vec3 lo, vec3 hi, vec3 p, vec3 q) {
    if (p.x < lo.x || p.y < lo.y || p.z < lo.z || p.x > hi.x || p.y > hi.y || p.z > hi.z) return 0.0f;
    float t = 1.0f;
    for (int k = 0; k < 3; k++) {
        float d = v3_get(q, k) - v3_get(p, k);
        if (fabsf(d) < 1e-9f) continue;
        float tk = ((d > 0.0f ? v3_get(hi, k) : v3_get(lo, k)) - v3_get(p, k)) / d;
        if (tk < t) t = tk;
    }
    return t > 0.0f ? t : 0.0f;
}

float rigid_chain_link_mass(float length, float thickness, float density) {
    float r = 0.5f * thickness, a = 0.5f * (length - thickness), b = fmaxf(0.5f * (0.62f * length - thickness), r);
    if (a < b) a = b;
    float centre_line = 4.0f * (a - b) + 2.0f * TL_PI * b; // the stadium's two straight sides and the two round ends
    return density * TL_PI * r * r * centre_line;
}

static int new_mesh_object(Scene* s, int mesh, const char* name, mat4 world) {
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!o) return -1;
    o->mesh = mesh;
    s->meshes[mesh].refcount++;
    object_set_world_matrix(o, world);
    return s->object_count - 1;
}

// The constraint belongs to a chain of links of that size: the joint keeps the tips in the holes (rb_solver.c)
static void chain_link_geometry(RigidConstraint* rc, float length, float width, float thickness) {
    float r = 0.5f * thickness, a = 0.5f * (length - thickness), b = fmaxf(0.5f * (width - thickness), r);
    if (a < b) a = b;
    rc->chain_link = true;
    rc->chain_st = a - b;
    rc->chain_hole = fmaxf(b - 2.0f * r, 0.05f * b);
    rc->chain_tip = a;
}

int rigid_ops_add_chain(Scene* s, const RigidChainSettings* cs) {
    RigidChainSettings c = *cs;
    if (c.link_length < 0.01f) c.link_length = 0.01f;
    if (c.thickness < 0.002f) c.thickness = 0.002f;
    if (c.thickness > 0.45f * c.link_length) c.thickness = 0.45f * c.link_length;
    float width = 0.62f * c.link_length;
    // Link pitch: the inner ends just meet (pulled chain)
    float a = 0.5f * (c.link_length - c.thickness), r = 0.5f * c.thickness;
    float pitch = 2.0f * a - 2.0f * r;
    if (pitch < 0.25f * c.link_length) pitch = 0.25f * c.link_length;
    vec3* pos = malloc(sizeof(vec3) * 4096);
    vec3* dir = malloc(sizeof(vec3) * 4096);
    if (!pos || !dir) {
        free(pos);
        free(dir);
        return -1;
    }
    // A straight chain held by objects starts and ends at their surfaces (from inside them its first links were
    // born in the anchor and the collision blew them apart), with the whole links that best fit between
    bool fit = c.curve < 0 && c.links <= 0 && (c.anchor_a >= 0 || c.anchor_b >= 0);
    if (fit) {
        vec3 from = c.from, to = c.to, lo, hi;
        if (c.anchor_a >= 0 && c.anchor_a < s->object_count) {
            object_world_bounds(s, &s->objects[c.anchor_a], &lo, &hi);
            from = v3_add(c.from, v3_scale(v3_sub(c.to, c.from), box_exit(lo, hi, c.from, c.to)));
        }
        if (c.anchor_b >= 0 && c.anchor_b < s->object_count) {
            object_world_bounds(s, &s->objects[c.anchor_b], &lo, &hi);
            to = v3_add(c.to, v3_scale(v3_sub(c.from, c.to), box_exit(lo, hi, c.to, c.from)));
        }
        float len = v3_len(v3_sub(to, from));
        c.from = from;
        c.to = to;
        c.links = (int)floorf(len / pitch + 0.5f);
        if (c.links < 1) c.links = 1;
    }
    int n = chain_path(s, &c, pitch, pos, dir, 4096);
    if (c.links > 0 && c.links < n) n = c.links;
    if (c.links > n && c.curve < 0) { // more links than fit: keep going in the same direction
        while (n < c.links && n < 4096) {
            pos[n] = v3_add(pos[n - 1], v3_scale(dir[n - 1], pitch));
            dir[n] = dir[n - 1];
            n++;
        }
    }
    if (n < 1) {
        free(pos);
        free(dir);
        return -1;
    }
    int mi = scene_alloc_mesh(s);
    if (mi < 0) {
        free(pos);
        free(dir);
        return -1;
    }
    rigid_chain_link_mesh(&s->meshes[mi], c.link_length, width, c.thickness);
    s->meshes[mi].refcount = 0;
    scene_deselect_all(s);
    int first = -1, prev = -1;
    vec3 up = v3(0, 0, 1);
    mat4 prev_w = mat4_identity();
    for (int i = 0; i < n; i++) {
        // The link's centre between its two pivots, its Z along the path, every other one turned 90 degrees
        vec3 z = dir[i];
        vec3 x = v3_cross(fabsf(v3_dot(z, up)) > 0.95f ? v3(1, 0, 0) : up, z);
        x = v3_norm(x);
        vec3 y = v3_cross(z, x);
        if (i & 1) {
            vec3 t = x;
            x = y;
            y = v3_scale(t, -1.0f);
        }
        vec3 centre = v3_add(pos[i], v3_scale(z, 0.5f * pitch));
        mat4 w = mat4_identity();
        w.m[0] = x.x, w.m[1] = x.y, w.m[2] = x.z;
        w.m[4] = y.x, w.m[5] = y.y, w.m[6] = y.z;
        w.m[8] = z.x, w.m[9] = z.y, w.m[10] = z.z;
        w.m[12] = centre.x, w.m[13] = centre.y, w.m[14] = centre.z;
        int o = new_mesh_object(s, mi, "ChainLink", w);
        if (o < 0) break;
        Object* ob = &s->objects[o];
        rigid_body_defaults(&ob->rigid, RB_ACTIVE);
        ob->rigid.shape = c.interlocked ? RB_SHAPE_COMPOUND : RB_SHAPE_CAPSULE; // compound: convex sectors of the ring
        ob->rigid.mass = c.mass;
        ob->rigid.friction = 0.6f;
        ob->rigid.linear_damping = 0.1f;
        ob->rigid.angular_damping = 0.2f;
        ob->color[0] = 0.55f, ob->color[1] = 0.56f, ob->color[2] = 0.6f;
        ob->selected = true;
        if (first < 0) first = o;
        if (prev >= 0) {
            // A joint that keeps each link's tip (the middle of its end wire) inside the other's hole (rb_solver.c,
            // chain_link): the play the two wires allow, at the place they hook (interlocked or not: only the shape
            // differs, a compound that keeps the hole or a capsule; on point joints the links spun freely about the
            // chain and lay flat against each other). Colliding wires of 2 to
            // 4 cm alone could not hold them: the contacts are made once per collision step, and a link turning in that
            // time slid its wire through the other's (the links came apart and spun). The pair does not collide (the
            // joint is its contact); the other links do. Its frame is the upper link's (Z along the chain); the Euler
            // limits below are what Blender gets (no pull apart, the slide into each other, the bend, the twist).
            mat4 jf = prev_w;
            jf.m[12] = pos[i].x, jf.m[13] = pos[i].y, jf.m[14] = pos[i].z;
            int k = rigid_constraint_add(s, RBC_GENERIC, prev, o, jf);
            if (k >= 0) {
                RigidConstraint* rc = &s->rigid.constraints[k];
                rc->disable_collisions = true;
                float side = 0.0f; // a pulled wire sits in the middle of the other link's end (its round end centres it)
                for (int ax = 0; ax < 6; ax++) rc->use_limit[ax] = true;
                rc->limit_lo[0] = -side, rc->limit_hi[0] = side;
                rc->limit_lo[1] = -side, rc->limit_hi[1] = side;
                rc->limit_lo[2] = -0.3f * pitch, rc->limit_hi[2] = 0.0f;
                chain_link_geometry(rc, c.link_length, width, c.thickness); // the tips in the holes, a 85 degree cone
                rc->limit_lo[3] = TL_DEG2RAD(-85.0f), rc->limit_hi[3] = TL_DEG2RAD(85.0f);
                rc->limit_lo[4] = TL_DEG2RAD(-75.0f), rc->limit_hi[4] = TL_DEG2RAD(75.0f);
                rc->limit_lo[5] = TL_DEG2RAD(-10.0f), rc->limit_hi[5] = TL_DEG2RAD(10.0f);
            }
        }
        prev_w = w;
        prev = o;
    }
    // Pins at the ends (point joints with the hook's friction: chain_link marks them)
    if (first >= 0 && (c.anchor_a >= 0 || c.pin_start)) {
        int k = rigid_constraint_add(s, RBC_POINT, c.anchor_a, first, mat4_translate(pos[0]));
        if (k >= 0) {
            s->rigid.constraints[k].disable_collisions = true;
            chain_link_geometry(&s->rigid.constraints[k], c.link_length, width, c.thickness);
        }
    }
    if (prev >= 0 && (c.anchor_b >= 0 || c.pin_end)) {
        vec3 end = v3_add(pos[n - 1], v3_scale(dir[n - 1], pitch));
        int k = rigid_constraint_add(s, RBC_POINT, prev, c.anchor_b, mat4_translate(end));
        if (k >= 0) {
            s->rigid.constraints[k].disable_collisions = true;
            chain_link_geometry(&s->rigid.constraints[k], c.link_length, width, c.thickness);
        }
    }
    if (first >= 0) s->active = first;
    s->rigid.enabled = true;
    free(pos);
    free(dir);
    return first;
}

// --- Presets -------------------------------------------------------------------------------------------------------------
static int box_at(Scene* s, int* mesh, const char* name, vec3 at, vec3 half, vec3 rot, int type, float color) {
    int o;
    if (*mesh < 0) {
        o = scene_add_primitive(s, PRIM_CUBE, at);
        if (o < 0) return -1;
        scene_rename_object(s, o, name);
        *mesh = s->objects[o].mesh;
        s->objects[o].loc = at;
    } else {
        o = new_mesh_object(s, *mesh, name, mat4_translate(at));
        if (o < 0) return -1;
    }
    Object* ob = &s->objects[o];
    ob->rot = rot;
    ob->scale = half; // the cube is 2 m
    rigid_body_defaults(&ob->rigid, type);
    ob->rigid.shape = RB_SHAPE_BOX;
    float h = color;
    ob->color[0] = 0.5f + 0.4f * sinf(h), ob->color[1] = 0.5f + 0.4f * sinf(h + 2.1f), ob->color[2] = 0.5f + 0.4f * sinf(h + 4.2f);
    return o;
}

static int ground_at(Scene* s, vec3 at, float half) {
    int mesh = -1;
    int g = box_at(s, &mesh, "Ground", v3_add(at, v3(0, 0, -0.5f)), v3(half, half, 0.5f), v3(0, 0, 0), RB_PASSIVE, 0.0f);
    if (g >= 0) s->objects[g].color[0] = s->objects[g].color[1] = s->objects[g].color[2] = 0.45f;
    return g;
}

static int preset_dominoes(Scene* s, vec3 at) {
    ground_at(s, at, 20.0f);
    int mesh = -1, first = -1;
    // An S of 40 dominoes 0.7 m apart (0.2 x 1 x 2 m), the first leaning into the second
    for (int i = 0; i < 40; i++) {
        float t = (float)i / 39.0f, ang = atan2f(8.0f * TL_PI * cosf(t * 2.0f * TL_PI), 24.0f); // across the path
        vec3 p = v3_add(at, v3(-12.0f + 24.0f * t, 4.0f * sinf(t * 2.0f * TL_PI), 1.0f));
        vec3 rot = v3(0, i == 0 ? TL_DEG2RAD(18.0f) : 0.0f, ang);
        int o = box_at(s, &mesh, "Domino", p, v3(0.1f, 0.5f, 1.0f), rot, RB_ACTIVE, (float)i * 0.15f);
        if (i == 0) first = o;
    }
    return first;
}

static int preset_box_stack(Scene* s, vec3 at) {
    ground_at(s, at, 20.0f);
    int mesh = -1, first = -1;
    // A pyramid of 10 rows (55 boxes of 1 m)
    for (int row = 0; row < 10; row++)
        for (int k = 0; k < 10 - row; k++) {
            vec3 p = v3_add(at, v3(((float)k - 0.5f * (float)(9 - row)) * 1.02f, 0, 0.5f + (float)row * 1.0f));
            int o = box_at(s, &mesh, "Box", p, v3(0.5f, 0.5f, 0.5f), v3(0, 0, 0), RB_ACTIVE, (float)(row * 3 + k) * 0.2f);
            if (first < 0) first = o;
        }
    // A heavy ball dropped on its side
    int ball = scene_add_uv_sphere(s, 32, 16, 0.6f, v3_add(at, v3(-2.6f, 0.15f, 16.0f)));
    if (ball >= 0) {
        rigid_body_defaults(&s->objects[ball].rigid, RB_ACTIVE);
        s->objects[ball].rigid.shape = RB_SHAPE_SPHERE;
        s->objects[ball].rigid.mass = 40.0f;
        scene_rename_object(s, ball, "Ball");
    }
    return first;
}

static int preset_falling_spheres(Scene* s, vec3 at) {
    ground_at(s, at, 20.0f);
    int wall = -1;
    // A 6 x 6 m box to fall into
    for (int k = 0; k < 4; k++) {
        float ang = TL_PI * 0.5f * (float)k;
        vec3 p = v3_add(at, v3(3.25f * cosf(ang), 3.25f * sinf(ang), 1.0f));
        int o = box_at(s, &wall, "Wall", p, v3(0.25f, 3.5f, 1.0f), v3(0, 0, ang), RB_PASSIVE, 3.0f);
        if (o >= 0) s->objects[o].color[0] = s->objects[o].color[1] = s->objects[o].color[2] = 0.6f;
    }
    int mesh = -1, first = -1;
    for (int i = 0; i < 500; i++) {
        int x = i % 10, y = (i / 10) % 10, z = i / 100;
        vec3 p = v3_add(at, v3(((float)x - 4.5f) * 0.55f + 0.05f * (float)(z & 1), ((float)y - 4.5f) * 0.55f, 4.0f + (float)z * 0.6f));
        int o;
        if (mesh < 0) {
            o = scene_add_uv_sphere(s, 16, 8, 0.25f, p);
            if (o < 0) break;
            mesh = s->objects[o].mesh;
            scene_rename_object(s, o, "Sphere");
        } else {
            o = new_mesh_object(s, mesh, "Sphere", mat4_translate(p));
            if (o < 0) break;
        }
        Object* ob = &s->objects[o];
        rigid_body_defaults(&ob->rigid, RB_ACTIVE);
        ob->rigid.shape = RB_SHAPE_SPHERE;
        ob->rigid.restitution = 0.4f;
        float h = (float)i * 0.37f;
        ob->color[0] = 0.5f + 0.4f * sinf(h), ob->color[1] = 0.5f + 0.4f * sinf(h + 2.1f), ob->color[2] = 0.5f + 0.4f * sinf(h + 4.2f);
        if (first < 0) first = o;
    }
    return first;
}

static int preset_demolition(Scene* s, vec3 at) {
    ground_at(s, at, 25.0f);
    int mesh = -1, first = -1;
    // A brick wall 12 x 10 (1 x 0.5 x 0.5 m bricks, every other row shifted)
    for (int row = 0; row < 10; row++)
        for (int k = 0; k < 12; k++) {
            float off = (row & 1) ? 0.5f : 0.0f;
            vec3 p = v3_add(at, v3(0, ((float)k - 5.5f) * 1.0f + off, 0.25f + (float)row * 0.5f));
            int o = box_at(s, &mesh, "Brick", p, v3(0.25f, 0.5f, 0.25f), v3(0, 0, 0), RB_ACTIVE, 0.4f + 0.05f * (float)row);
            if (o >= 0) {
                Object* ob = &s->objects[o];
                ob->rigid.mass = 2.0f;
                ob->color[0] = 0.62f, ob->color[1] = 0.28f + 0.03f * (float)(k % 3), ob->color[2] = 0.2f;
            }
            if (first < 0) first = o;
        }
    // A wrecking ball on a hinge from a crane arm, let go 60 degrees out
    vec3 pivot = v3_add(at, v3(-6.0f, 0, 11.0f));
    int arm_mesh = -1;
    int arm = box_at(s, &arm_mesh, "CraneArm", pivot, v3(0.3f, 0.3f, 0.3f), v3(0, 0, 0), RB_PASSIVE, 1.0f);
    float L = 8.0f, ang = TL_DEG2RAD(60.0f);
    vec3 bp = v3_add(pivot, v3(-L * sinf(ang), 0, -L * cosf(ang)));
    int ball = scene_add_uv_sphere(s, 32, 16, 1.0f, bp);
    if (ball >= 0 && arm >= 0) {
        Object* ob = &s->objects[ball];
        rigid_body_defaults(&ob->rigid, RB_ACTIVE);
        ob->rigid.shape = RB_SHAPE_SPHERE;
        ob->rigid.mass = 400.0f;
        ob->color[0] = ob->color[1] = ob->color[2] = 0.15f;
        scene_rename_object(s, ball, "WreckingBall");
        // The rope: a chain of capsule links on point joints from the arm to the ball
        RigidChainSettings c;
        rigid_chain_defaults(&c);
        c.from = pivot;
        c.to = v3_add(bp, v3_scale(v3_norm(v3_sub(pivot, bp)), 1.0f));
        c.link_length = 0.5f;
        c.thickness = 0.08f;
        c.mass = rigid_chain_link_mass(c.link_length, c.thickness, 7860.0f); // steel (2 kg links stretched 11% under the ball)
        c.interlocked = false;
        c.anchor_a = arm;
        c.anchor_b = ball;
        c.pin_end = true;
        rigid_ops_add_chain(s, &c);
    }
    return first;
}

static int preset_hanging_chain(Scene* s, vec3 at, bool swinging) {
    int mesh = -1;
    vec3 top = v3_add(at, v3(0, 0, 6.0f));
    int anchor = box_at(s, &mesh, "ChainAnchor", top, v3(0.15f, 0.15f, 0.15f), v3(0, 0, 0), RB_PASSIVE, 2.0f);
    RigidChainSettings c;
    rigid_chain_defaults(&c);
    c.from = top;
    c.to = swinging ? v3_add(top, v3(4.0f, 0, -0.1f)) : v3_add(top, v3(0, 0, -4.0f));
    c.links = 24;
    c.anchor_a = anchor;
    c.interlocked = true;
    if (!swinging) ground_at(s, at, 10.0f);
    return rigid_ops_add_chain(s, &c);
}

int rigid_preset_build(Scene* s, int preset, vec3 at) {
    int r = -1;
    switch (preset) {
    case RIGID_PRESET_DOMINOES: r = preset_dominoes(s, at); break;
    case RIGID_PRESET_BOX_STACK: r = preset_box_stack(s, at); break;
    case RIGID_PRESET_FALLING_SPHERES: r = preset_falling_spheres(s, at); break;
    case RIGID_PRESET_DEMOLITION: r = preset_demolition(s, at); break;
    case RIGID_PRESET_HANGING_CHAIN: r = preset_hanging_chain(s, at, true); break;
    case RIGID_PRESET_CHAIN: r = preset_hanging_chain(s, at, false); break;
    default: break;
    }
    s->rigid.enabled = true;
    scene_update_world(s);
    return r;
}

const char* rigid_preset_name(int preset) {
    static const char* const n[RIGID_PRESET_COUNT] = { N_("Dominós"), N_("Pilha de caixas"), N_("Esferas caindo"), N_("Demolição"),
                                                       N_("Corrente pendurada"), N_("Corrente") };
    return preset >= 0 && preset < RIGID_PRESET_COUNT ? n[preset] : "";
}

const char* rigid_preset_hint(int preset) {
    static const char* const n[RIGID_PRESET_COUNT] = {
        N_("Quarenta dominós num S, o primeiro inclinado"),
        N_("Uma pirâmide de 55 caixas e uma bola pesada caindo nela"),
        N_("Quinhentas esferas caindo numa caixa"),
        N_("Um muro de tijolos e uma bola de demolição na corrente"),
        N_("Uma corrente de elos encaixados solta na horizontal"),
        N_("Uma corrente de elos encaixados pendurada no cursor"),
    };
    return preset >= 0 && preset < RIGID_PRESET_COUNT ? n[preset] : "";
}
